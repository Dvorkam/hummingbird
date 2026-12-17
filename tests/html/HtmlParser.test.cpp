#include "html/HtmlParser.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <string>

#include "core/dom/DomDepthLimit.h"
#include "html/HtmlTagMetadata.h"
#include "html/HtmlTagNames.h"
#include "style/registry/CssPropertyNames.h"

using namespace Hummingbird::Html;
namespace TagNames = Hummingbird::Html::TagNames;
namespace PropertyNames = Hummingbird::Css::PropertyNames;

namespace {
const Hummingbird::DOM::Element* element_by_id(const Hummingbird::DOM::Node* node, std::string_view id);
// Since T-HTML-TREE-SKELETON-1 every parsed DOCUMENT is `root > html > head +
// body`, whether or not the author wrote those tags — which is what the HTML
// spec's tree construction guarantees and what `document.body` depends on.
// Content tests navigate through this rather than indexing off the root, so
// they assert what they are actually about.
Hummingbird::DOM::Node* body_of(const Hummingbird::Html::Parser::Result& result) {
    if (!result.dom) return nullptr;
    for (const auto& child : result.dom->get_children()) {
        auto* html = dynamic_cast<Hummingbird::DOM::Element*>(child.get());
        if (!html || html->get_tag_name() != TagNames::Html) continue;
        for (const auto& grandchild : html->get_children()) {
            auto* element = dynamic_cast<Hummingbird::DOM::Element*>(grandchild.get());
            if (element && element->get_tag_name() == TagNames::Body) {
                return element;
            }
        }
    }
    return nullptr;
}
}  // namespace

TEST(HtmlParserTest, DepthLimitKeepsBoundaryTextAndFollowingSibling) {
    using Hummingbird::DOM::kMaxDomDepth;
    // root/html/body occupy three levels; the leaf text occupies one more.
    std::string html;
    for (size_t i = 0; i < kMaxDomDepth - 4; ++i) html += "<div>";
    html += "kept";
    for (size_t i = 0; i < kMaxDomDepth - 4; ++i) html += "</div>";
    html += "<p id='after'>sibling</p>";

    Hummingbird::Core::ArenaAllocator arena(1 << 18);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto* cursor = body_of(result);
    ASSERT_NE(cursor, nullptr);
    for (size_t i = 0; i < kMaxDomDepth - 4; ++i) {
        ASSERT_FALSE(cursor->get_children().empty());
        cursor = cursor->first_child();
    }
    ASSERT_EQ(cursor->get_children().size(), 1u);
    auto* text = dynamic_cast<Hummingbird::DOM::Text*>(cursor->first_child());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_text(), "kept");
    ASSERT_EQ(body_of(result)->get_children().size(), 2u);
    EXPECT_NE(element_by_id(result.dom.get(), "after"), nullptr);
}

TEST(HtmlParserTest, DepthLimitDropsOverdeepSubtreeAndRecoversAtItsEnd) {
    using Hummingbird::DOM::kMaxDomDepth;
    std::string html;
    for (size_t i = 0; i < kMaxDomDepth - 3; ++i) html += "<div>";
    html += "<section><span>omitted</span><br></section><p id='inside'>kept</p>";
    for (size_t i = 0; i < kMaxDomDepth - 3; ++i) html += "</div>";
    html += "<p id='after'>sibling</p>";

    Hummingbird::Core::ArenaAllocator arena(1 << 18);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    EXPECT_EQ(element_by_id(result.dom.get(), "inside"), nullptr);
    EXPECT_NE(element_by_id(result.dom.get(), "after"), nullptr);
    auto* cursor = body_of(result);
    for (size_t i = 0; i < kMaxDomDepth - 3; ++i) {
        ASSERT_NE(cursor, nullptr);
        cursor = cursor->first_child();
    }
    ASSERT_NE(cursor, nullptr);
    EXPECT_TRUE(cursor->get_children().empty());
}

TEST(HtmlParserTest, SimpleTreeConstruction) {
    std::string_view html = "<html><body><p>Hello</p></body></html>";
    Hummingbird::Core::ArenaAllocator arena(1024);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(result.dom->get_children().size(), 1u);
    auto html_node = result.dom->get_children()[0].get();
    // head is always present now, even when the markup omits it entirely.
    ASSERT_EQ(html_node->get_children().size(), 2u);
    auto* body_node = body_of(result);
    ASSERT_NE(body_node, nullptr);
    ASSERT_EQ(body_node->get_children().size(), 1u);
}

TEST(HtmlParserTest, DepthLimitRecoversWhenMalformedContentClosesAnAcceptedAncestor) {
    using Hummingbird::DOM::kMaxDomDepth;
    std::string html;
    for (size_t i = 0; i < kMaxDomDepth - 3; ++i) html += "<div>";
    // The omitted section never closes. Closing accepted divs must still
    // release skip mode; leave room for the sibling's text.
    html += "<section><aside><br></div></div><p id='recovered'>visible</p>";
    for (size_t i = 0; i < kMaxDomDepth - 5; ++i) html += "</div>";
    html += "<p id='after'>tail</p>";
    Hummingbird::Core::ArenaAllocator arena(1 << 18);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto* recovered = element_by_id(result.dom.get(), "recovered");
    ASSERT_NE(recovered, nullptr);
    ASSERT_EQ(recovered->get_children().size(), 1u);
    auto* text = dynamic_cast<Hummingbird::DOM::Text*>(recovered->get_children().front().get());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_text(), "visible");
    EXPECT_NE(element_by_id(result.dom.get(), "after"), nullptr);
}

TEST(HtmlParserTest, CoalescesAdjacentTextNodes) {
    std::string_view html = "<div>Hello <!--comment-->World</div>";
    Hummingbird::Core::ArenaAllocator arena(2048);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(body_of(result)->get_children().size(), 1u);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(div_node, nullptr);
    ASSERT_EQ(div_node->get_children().size(), 1u);
    auto text_node = dynamic_cast<Hummingbird::DOM::Text*>(div_node->get_children()[0].get());
    ASSERT_NE(text_node, nullptr);
    EXPECT_EQ(text_node->get_text(), "Hello World");
}

TEST(HtmlParserTest, HandlesVoidAndSelfClosingTagsWithoutStackingChildren) {
    std::string_view html = "<div>Hello<br/>World<img src='x'/></div>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(div_node, nullptr);
    const auto& children = div_node->get_children();
    ASSERT_EQ(children.size(), 4u);
    auto leading_text = dynamic_cast<Hummingbird::DOM::Text*>(children[0].get());
    ASSERT_NE(leading_text, nullptr);
    EXPECT_EQ(leading_text->get_text(), "Hello");

    auto br_node = dynamic_cast<Hummingbird::DOM::Element*>(children[1].get());
    ASSERT_NE(br_node, nullptr);
    EXPECT_EQ(br_node->get_tag_name(), TagNames::Br);

    auto trailing_text = dynamic_cast<Hummingbird::DOM::Text*>(children[2].get());
    ASSERT_NE(trailing_text, nullptr);
    EXPECT_EQ(trailing_text->get_text(), "World");

    auto img_node = dynamic_cast<Hummingbird::DOM::Element*>(children[3].get());
    ASSERT_NE(img_node, nullptr);
    EXPECT_EQ(img_node->get_tag_name(), TagNames::Img);
}

TEST(HtmlParserTest, TreatsMalformedTagsAsText) {
    std::string_view html = "<div><>< > </><\n></div>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(div_node, nullptr);
    const auto& children = div_node->get_children();
    ASSERT_EQ(children.size(), 1u);
    auto text_node = dynamic_cast<Hummingbird::DOM::Text*>(children[0].get());
    ASSERT_NE(text_node, nullptr);
    EXPECT_EQ(text_node->get_text(), "<>< > </><\n>");
}

TEST(HtmlParserTest, TracksUnsupportedTags) {
    std::string_view html = "<custom><inner/></custom><video></video>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    const auto& unsupported = result.unsupported_tags;
    EXPECT_EQ(unsupported.size(), 3u);
    EXPECT_TRUE(unsupported.count("custom"));
    EXPECT_TRUE(unsupported.count("inner"));
    EXPECT_TRUE(unsupported.count("video"));
}

TEST(HtmlParserTest, SemanticTagsAreSupported) {
    std::string_view html = "<main><section><article></article></section></main>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    const auto& unsupported = result.unsupported_tags;
    EXPECT_FALSE(unsupported.count("main"));
    EXPECT_FALSE(unsupported.count("section"));
    EXPECT_FALSE(unsupported.count("article"));
}

namespace {
// Parses `html` and returns the first <textarea> found, so the textarea cases
// below can assert on its folded-in value.
Hummingbird::DOM::Element* first_textarea(Hummingbird::DOM::Node* node) {
    if (auto* element = dynamic_cast<Hummingbird::DOM::Element*>(node)) {
        if (element->get_tag_name() == TagNames::Textarea) {
            return element;
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = first_textarea(child.get())) {
            return found;
        }
    }
    return nullptr;
}
}  // namespace

TEST(HtmlParserTest, TextareaIsSupported) {
    std::string_view html = "<form><textarea name=\"text\"></textarea></form>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    EXPECT_FALSE(result.unsupported_tags.count("textarea"));
}

// A textarea's content is its default value, not child text. The parser folds it
// into `value` so the control has exactly one owner and nothing renders beneath
// it.
TEST(HtmlParserTest, TextareaContentBecomesItsValueRatherThanChildText) {
    std::string_view html = "<textarea name=\"text\">existing draft</textarea>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    auto* textarea = first_textarea(result.dom.get());
    ASSERT_NE(textarea, nullptr);
    const auto* value = textarea->find_attribute("value");
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, "existing draft");
    EXPECT_TRUE(textarea->get_children().empty());
}

TEST(HtmlParserTest, TextareaValueDecodesEntitiesAndKeepsMarkupLiteral) {
    // Escapable raw text: `<` and `&` were escaped to survive serialization, so
    // entities decode but the result is never re-tokenized as markup.
    std::string_view html = "<textarea>a &lt; b &amp;&amp; c <b>not bold</b></textarea>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    auto* textarea = first_textarea(result.dom.get());
    ASSERT_NE(textarea, nullptr);
    const auto* value = textarea->find_attribute("value");
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, "a < b && c <b>not bold</b>");
    EXPECT_TRUE(textarea->get_children().empty());
}

TEST(HtmlParserTest, TextareaDropsOneLeadingNewlineAfterTheStartTag) {
    // Per the HTML spec that newline is a serialization artifact; a second one is
    // real content.
    std::string_view html = "<textarea>\nkept\n</textarea>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    auto* textarea = first_textarea(result.dom.get());
    ASSERT_NE(textarea, nullptr);
    const auto* value = textarea->find_attribute("value");
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, "kept\n");
}

TEST(HtmlParserTest, TextareaContentDoesNotCloseTheEnclosingForm) {
    // Without RCDATA tokenization a '<' in the draft would open a bogus element
    // and drag the submit button out of the form.
    std::string_view html = "<form><textarea>3 < 4</textarea><input type=\"submit\"></form>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    auto* textarea = first_textarea(result.dom.get());
    ASSERT_NE(textarea, nullptr);
    const auto* value = textarea->find_attribute("value");
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, "3 < 4");

    auto* form = dynamic_cast<Hummingbird::DOM::Element*>(textarea->get_parent());
    ASSERT_NE(form, nullptr);
    EXPECT_EQ(form->get_tag_name(), TagNames::Form);
    EXPECT_EQ(form->get_children().size(), 2u);  // textarea + submit, no stray node
}

// Raw text is literal all the way down: expanding entities here would rewrite the
// source the JS engine executes.
TEST(HtmlParserTest, ScriptBodyKeepsCharacterReferencesLiteral) {
    // Written inside <body>: a <script> before any body content belongs in the
    // head (T-HTML-IMPLIED-BODY-1), and placement is not what this test is about.
    std::string_view html = "<body><script>var s = \"&amp;\";</script>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    auto* script = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->get_children().size(), 1u);
    auto* text = dynamic_cast<Hummingbird::DOM::Text*>(script->get_children()[0].get());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_text(), "var s = \"&amp;\";");
}

TEST(HtmlParserTest, CustomElementsAreSupported) {
    std::string_view html = "<my-widget><x-child></x-child></my-widget>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    const auto& unsupported = result.unsupported_tags;
    EXPECT_FALSE(unsupported.count("my-widget"));
    EXPECT_FALSE(unsupported.count("x-child"));
}

TEST(HtmlParserTest, DedupesUnsupportedTagWarnings) {
    std::string_view html = "<custom></custom><custom></custom>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    EXPECT_EQ(result.unsupported_tags.size(), 1u);
    EXPECT_TRUE(result.unsupported_tags.count("custom"));
}

TEST(HtmlParserTest, ScriptContentIsRawTextAndDoesNotLeakTags) {
    std::string_view html =
        "<html><body><script>var a = '<img src=\"http://evil/x.png\">';\n"
        "var b = '<link rel=\"stylesheet\" href=\"http://evil/x.css\">';\n"
        "if (a < b || b > a) {}</script></body></html>";
    Hummingbird::Core::ArenaAllocator arena(8192);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    // Markup-looking strings inside the script are raw text: no fake elements,
    // so nothing is discovered as an image or stylesheet resource.
    EXPECT_TRUE(result.image_links.empty());
    EXPECT_TRUE(result.stylesheet_links.empty());
    EXPECT_FALSE(result.unsupported_tags.count("img"));
    EXPECT_FALSE(result.unsupported_tags.count("link"));
}

TEST(HtmlParserTest, StyleContentIsRawText) {
    std::string_view html = "<html><head><style>a::before{content:'<b>'}</style></head></html>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(result.style_blocks.size(), 1u);
    // The '<b>' inside the CSS string is preserved as literal text, not a tag.
    EXPECT_NE(result.style_blocks[0].find("content:'<b>'"), std::string::npos);
}

TEST(HtmlParserTest, RawTextStopsAtMatchingEndTagCaseInsensitive) {
    // The </SCRIPT> ends raw text; the following <p> is a real element.
    std::string_view html = "<body><script>x < 1</SCRIPT><p>after</p></body>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    // Find the <p> element and confirm its text is "after".
    std::function<Hummingbird::DOM::Element*(Hummingbird::DOM::Node*)> find_p =
        [&](Hummingbird::DOM::Node* node) -> Hummingbird::DOM::Element* {
        for (const auto& child : node->get_children()) {
            if (auto* el = dynamic_cast<Hummingbird::DOM::Element*>(child.get())) {
                if (el->get_tag_name() == TagNames::P) return el;
                if (auto* found = find_p(el)) return found;
            }
        }
        return nullptr;
    };
    auto* p = find_p(result.dom.get());
    ASSERT_NE(p, nullptr);
    ASSERT_EQ(p->get_children().size(), 1u);
    auto* text = dynamic_cast<Hummingbird::DOM::Text*>(p->get_children()[0].get());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_text(), "after");
}

TEST(HtmlParserTest, DoesNotWarnForSvgChildElements) {
    std::string_view html = "<svg><rect></rect><circle/></svg>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    EXPECT_FALSE(result.unsupported_tags.count("rect"));
    EXPECT_FALSE(result.unsupported_tags.count("circle"));
}

TEST(HtmlParserTest, AutoClosesParagraphBeforeBlockTags) {
    std::string_view html = "<p>First<p>Second<dl><dt>Term</dt></dl><p>Third</p>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(body_of(result)->get_children().size(), 4u);
    auto first = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    auto second = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[1].get());
    auto dl = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[2].get());
    auto third = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[3].get());
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(dl, nullptr);
    ASSERT_NE(third, nullptr);
    EXPECT_EQ(first->get_tag_name(), TagNames::P);
    EXPECT_EQ(second->get_tag_name(), TagNames::P);
    EXPECT_EQ(dl->get_tag_name(), TagNames::Dl);
    EXPECT_EQ(third->get_tag_name(), TagNames::P);
}

TEST(HtmlParserTest, HandlesUnclosedTags) {
    std::string_view html = "<div><span>hello";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(body_of(result)->get_children().size(), 1u);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(div_node, nullptr);
    EXPECT_EQ(div_node->get_tag_name(), TagNames::Div);
    ASSERT_EQ(div_node->get_children().size(), 1u);
    auto span_node = dynamic_cast<Hummingbird::DOM::Element*>(div_node->get_children()[0].get());
    ASSERT_NE(span_node, nullptr);
    EXPECT_EQ(span_node->get_tag_name(), TagNames::Span);
}

TEST(HtmlParserTest, IgnoresUnexpectedEndTags) {
    std::string_view html = "<div>hi</span><p>ok</p>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(body_of(result)->get_children().size(), 1u);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(div_node, nullptr);
    EXPECT_EQ(div_node->get_tag_name(), TagNames::Div);
    ASSERT_GE(div_node->get_children().size(), 2u);
    auto paragraph_node = dynamic_cast<Hummingbird::DOM::Element*>(div_node->get_children()[1].get());
    ASSERT_NE(paragraph_node, nullptr);
    EXPECT_EQ(paragraph_node->get_tag_name(), TagNames::P);
}

TEST(HtmlParserTest, DecodesNamedEntities) {
    std::string_view html = "<p>A &mdash; B &amp; C &lt; D &gt; E &quot;F&quot; &apos;G&apos; &nbsp;H</p>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto p_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(p_node, nullptr);
    ASSERT_EQ(p_node->get_children().size(), 1u);
    auto text_node = dynamic_cast<Hummingbird::DOM::Text*>(p_node->get_children()[0].get());
    ASSERT_NE(text_node, nullptr);
    // Byte-escaped UTF-8 so the assertion is independent of the compiler's
    // execution charset (\uXXXX narrow literals are not, without /utf-8).
    const std::string expected = "A \xE2\x80\x94 B & C < D > E \"F\" 'G' \xC2\xA0H";
    EXPECT_EQ(text_node->get_text(), expected);
}

TEST(HtmlParserTest, DecodesExtendedAndNumericEntities) {
    std::string_view html = "<p>&larr; &middot; &rarr; &hellip; &#8212; &#x2192; &bogus; &#xZZ;</p>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto p_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(p_node, nullptr);
    ASSERT_EQ(p_node->get_children().size(), 1u);
    auto text_node = dynamic_cast<Hummingbird::DOM::Text*>(p_node->get_children()[0].get());
    ASSERT_NE(text_node, nullptr);
    const std::string expected =
        "\xE2\x86\x90 \xC2\xB7 \xE2\x86\x92 \xE2\x80\xA6 \xE2\x80\x94 \xE2\x86\x92 &bogus; &#xZZ;";
    EXPECT_EQ(text_node->get_text(), expected);
}

TEST(HtmlParserTest, DecodesAccentedNamedEntitiesEndToEnd) {
    // Story 10.0.2's whole point, through the real parser: before the full table
    // this rendered as the literal source text `caf&eacute;`, which is what a
    // French, Czech, German or Spanish page looked like throughout.
    std::string_view html = "<p>caf&eacute; &middot; p&rcaron;&iacute;li&scaron; &middot; Gr&ouml;&szlig;e</p>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto p_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(p_node, nullptr);
    ASSERT_EQ(p_node->get_children().size(), 1u);
    auto text_node = dynamic_cast<Hummingbird::DOM::Text*>(p_node->get_children()[0].get());
    ASSERT_NE(text_node, nullptr);
    const std::string expected =
        "caf\xC3\xA9 \xC2\xB7 p\xC5\x99\xC3\xADli\xC5\xA1 \xC2\xB7 Gr\xC3\xB6\xC3\x9F"
        "e";
    EXPECT_EQ(text_node->get_text(), expected);
}

TEST(HtmlParserTest, PopsToMatchingAncestorOnMismatchedEndTag) {
    // </div> closes both <p> and <span> scopes, then the trailing <p> should attach to root.
    std::string_view html = "<div><span><p>inner</div><p>after</p>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    ASSERT_EQ(body_of(result)->get_children().size(), 2u);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    auto trailing_p = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[1].get());
    ASSERT_NE(div_node, nullptr);
    ASSERT_NE(trailing_p, nullptr);
    EXPECT_EQ(div_node->get_tag_name(), TagNames::Div);

    ASSERT_EQ(div_node->get_children().size(), 1u);
    auto span_node = dynamic_cast<Hummingbird::DOM::Element*>(div_node->get_children()[0].get());
    ASSERT_NE(span_node, nullptr);
    EXPECT_EQ(span_node->get_tag_name(), TagNames::Span);

    ASSERT_EQ(span_node->get_children().size(), 1u);
    auto inner_p = dynamic_cast<Hummingbird::DOM::Element*>(span_node->get_children()[0].get());
    ASSERT_NE(inner_p, nullptr);
    EXPECT_EQ(inner_p->get_tag_name(), TagNames::P);
    ASSERT_EQ(inner_p->get_children().size(), 1u);
    auto text = dynamic_cast<Hummingbird::DOM::Text*>(inner_p->get_children()[0].get());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_text(), "inner");
}

TEST(HtmlParserTest, IsCaseInsensitiveForTags) {
    std::string_view html = "<DIV><A HREF='#'>Link</A></DIV>";
    Hummingbird::Core::ArenaAllocator arena(2048);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto div_node = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(div_node, nullptr);
    EXPECT_EQ(div_node->get_tag_name(), TagNames::Div);
    auto a_node = dynamic_cast<Hummingbird::DOM::Element*>(div_node->get_children()[0].get());
    ASSERT_NE(a_node, nullptr);
    EXPECT_EQ(a_node->get_tag_name(), TagNames::A);
    auto text_node = dynamic_cast<Hummingbird::DOM::Text*>(a_node->get_children()[0].get());
    ASSERT_NE(text_node, nullptr);
    EXPECT_EQ(text_node->get_text(), "Link");
}

TEST(HtmlParserTest, ExtractsStyleBlocks) {
    std::string_view html = "<style>body { color: red; }</style><p>Hi</p>";
    Hummingbird::Core::ArenaAllocator arena(2048);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    const auto& styles = result.style_blocks;
    ASSERT_EQ(styles.size(), 1u);
    EXPECT_NE(styles[0].find(TagNames::Body), std::string::npos);
    EXPECT_NE(styles[0].find(PropertyNames::Color), std::string::npos);
}

TEST(HtmlParserTest, DiscoversStylesheetLinks) {
    std::string_view html =
        "<head><link rel=\"stylesheet\" href=\"site.css\"></head><body><link href='print.css' rel='StyleSheet'></body>";
    Hummingbird::Core::ArenaAllocator arena(2048);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_EQ(result.stylesheet_links.size(), 2u);
    EXPECT_EQ(result.stylesheet_links[0], "site.css");
    EXPECT_EQ(result.stylesheet_links[1], "print.css");
}

TEST(HtmlParserTest, DiscoversImageLinks) {
    std::string_view html = "<body><img src='images/a.png'><img SRC=\"/b.jpg\"></body>";
    Hummingbird::Core::ArenaAllocator arena(2048);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_EQ(result.image_links.size(), 2u);
    EXPECT_EQ(result.image_links[0], "images/a.png");
    EXPECT_EQ(result.image_links[1], "/b.jpg");
}

TEST(HtmlParserTest, AutoClosesListItems) {
    std::string_view html = "<ul><li>One<li>Two</ul>";
    Hummingbird::Core::ArenaAllocator arena(2048);
    Hummingbird::Html::Parser parser(arena, html);
    auto result = parser.parse();

    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(body_of(result)->get_children().size(), 1u);
    auto* ul = dynamic_cast<Hummingbird::DOM::Element*>(body_of(result)->get_children()[0].get());
    ASSERT_NE(ul, nullptr);
    EXPECT_EQ(ul->get_tag_name(), TagNames::Ul);
    EXPECT_EQ(ul->get_children().size(), 2u);
}

TEST(HtmlParserTest, MovesBodyOutOfHead) {
    std::string_view html = "<html><head><body><p>Hi</p></body></head></html>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Hummingbird::Html::Parser parser(arena, html);
    auto result = parser.parse();

    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(result.dom->get_children().size(), 1u);
    auto* html_node = dynamic_cast<Hummingbird::DOM::Element*>(result.dom->get_children()[0].get());
    ASSERT_NE(html_node, nullptr);
    ASSERT_EQ(html_node->get_tag_name(), TagNames::Html);

    ASSERT_EQ(html_node->get_children().size(), 2u);
    auto* head = dynamic_cast<Hummingbird::DOM::Element*>(html_node->get_children()[0].get());
    auto* body = dynamic_cast<Hummingbird::DOM::Element*>(html_node->get_children()[1].get());
    ASSERT_NE(head, nullptr);
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(head->get_tag_name(), TagNames::Head);
    EXPECT_EQ(body->get_tag_name(), TagNames::Body);
}

TEST(HtmlParserTest, FragmentSkeletonTagsCloseLikeOrdinaryElements) {
    // Document parsing keeps its implied skeleton open, but fragment parsing
    // has no implied skeleton. Treating </body> as special here left every
    // following node nested inside a literal <body> inserted through innerHTML.
    std::string_view html = "<body><p>inside</p></body><span>after</span>";
    Hummingbird::Core::ArenaAllocator arena(4096);
    Parser parser(arena, html, Parser::Mode::Fragment);
    auto result = parser.parse();

    ASSERT_NE(result.dom, nullptr);
    ASSERT_EQ(result.dom->get_children().size(), 2u);
    auto* body = dynamic_cast<Hummingbird::DOM::Element*>(result.dom->get_children()[0].get());
    auto* span = dynamic_cast<Hummingbird::DOM::Element*>(result.dom->get_children()[1].get());
    ASSERT_NE(body, nullptr);
    ASSERT_NE(span, nullptr);
    EXPECT_EQ(body->get_tag_name(), TagNames::Body);
    EXPECT_EQ(span->get_tag_name(), TagNames::Span);
}

// --- T-HTML-ATTR-ENTITY-DECODE-1 -------------------------------------------
namespace {
// First element with the given id, anywhere in the tree.
const Hummingbird::DOM::Element* element_by_id(const Hummingbird::DOM::Node* node, std::string_view id) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
        if (const auto* value = element->find_attribute("id"); value && *value == id) {
            return element;
        }
    }
    for (const auto& child : node->get_children()) {
        if (const auto* found = element_by_id(child.get(), id)) return found;
    }
    return nullptr;
}

std::string attribute_of(const Hummingbird::DOM::Node* root, std::string_view id, const char* name) {
    const auto* element = element_by_id(root, id);
    if (!element) return "<missing element>";
    const auto* value = element->find_attribute(name);
    return value ? *value : std::string("<missing attribute>");
}
}  // namespace

// Character references were decoded in character data but NOT in attribute
// values, so every URL containing an ampersand — which HTML *requires* be
// written `&amp;` — reached the network with the entity intact. Found by a line
// in a live browsing log:
//   http error: url=.../wiki/Sam_&amp;_Max:_Freelance_Police status=404
// on an article that exists.
TEST(HtmlParserTest, DecodesCharacterReferencesInAttributeValues) {
    std::string_view html =
        "<html><body>"
        "<a id='real' href='/wiki/Sam_&amp;_Max:_Freelance_Police'>x</a>"
        "<a id='query' href='/search?a=1&amp;b=2&amp;c=3'>y</a>"
        "<img id='img' alt='&quot;quoted&quot; &lt;tag&gt;' src='/i.png'>"
        "<a id='numeric' href='/n?x=&#38;&#x26;'>z</a>"
        "<p id='title' title='&copy;&nbsp;end'>t</p>"
        "</body></html>";
    Hummingbird::Core::ArenaAllocator arena(8192);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    // The exact failure from the log.
    EXPECT_EQ(attribute_of(result.dom.get(), "real", "href"), "/wiki/Sam_&_Max:_Freelance_Police");
    // Every separator in a query string, not just the first.
    EXPECT_EQ(attribute_of(result.dom.get(), "query", "href"), "/search?a=1&b=2&c=3");
    EXPECT_EQ(attribute_of(result.dom.get(), "img", "alt"), "\"quoted\" <tag>");
    // Numeric references, decimal and hex.
    EXPECT_EQ(attribute_of(result.dom.get(), "numeric", "href"), "/n?x=&&");
    // A named non-ASCII entity plus a non-breaking space, as UTF-8 bytes.
    // Split literal: an \x escape is greedy, so "\xA0end" would parse as one
    // out-of-range hex escape rather than U+00A0 followed by "end".
    EXPECT_EQ(attribute_of(result.dom.get(), "title", "title"),
              "\xC2\xA9\xC2\xA0"
              "end");
}

// The other half of the spec's rule: a semicolon-less reference in an attribute
// followed by `=` or an alphanumeric must stay literal. Legacy query strings
// depend on it — `?a=1&amp=2` means what it says, and "helpfully" decoding
// `&amp` there would corrupt a URL that was never wrong.
//
// **This test used to hold for a different reason.** Until story 10.0.2 the
// decoder knew only semicolon-TERMINATED names, so there was nothing here to
// decode and the rule cost nothing. The table now carries HTML's 106 legacy
// semicolon-less names, `&amp` matches on its own, and the protection is an
// explicit `EntityContext::AttributeValue` argument at the call site. Same
// assertions, load-bearing for the first time.
TEST(HtmlParserTest, LeavesUnterminatedAndUnknownReferencesAloneInAttributes) {
    std::string_view html =
        "<html><body>"
        "<a id='bare' href='/q?a=1&amp=2&lt=3'>x</a>"
        "<a id='wordy' href='/q?x=1&ampersand=2'>y</a>"
        "<a id='unknown' href='/q?v=&notanentity;'>z</a>"
        "<a id='lone' href='/q?a=1&b=2'>w</a>"
        "</body></html>";
    Hummingbird::Core::ArenaAllocator arena(8192);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    EXPECT_EQ(attribute_of(result.dom.get(), "bare", "href"), "/q?a=1&amp=2&lt=3")
        << "`&amp` and `&lt` are real names, but a following '=' makes them ambiguous in an attribute";
    EXPECT_EQ(attribute_of(result.dom.get(), "wordy", "href"), "/q?x=1&ampersand=2")
        << "`&amp` matches, then an alphanumeric follows, so it is not a reference here";
    EXPECT_EQ(attribute_of(result.dom.get(), "unknown", "href"), "/q?v=&notanentity;")
        << "`&not` matches and 'a' follows it — ambiguous, so the whole run stays literal";
    EXPECT_EQ(attribute_of(result.dom.get(), "lone", "href"), "/q?a=1&b=2")
        << "a bare ampersand is already correct and must not change";
}

// The half of T-HTML-ATTR-ENTITY-DECODE-1 the first fix missed, caught by a live
// log line:
//   [warn] [image] decode failed: .../start?useformat=desktop&amp;type=1x1&amp;usesul3=1
// `apply_attributes` decoded the DOM, but the resource-link lists the loader
// actually fetches from were still built out of the RAW token. So a link
// navigated correctly while the identical URL as an <img src> was requested with
// the entity intact.
TEST(HtmlParserTest, ResourceLinkListsCarryDecodedUrls) {
    std::string_view html =
        "<html><head>"
        "<link rel='stylesheet' href='/w/load.php?lang=en&amp;modules=startup&amp;only=styles'>"
        "</head><body>"
        "<img src='/wiki/Special:CentralAutoLogin/start?useformat=desktop&amp;type=1x1&amp;usesul3=1'>"
        "</body></html>";
    Hummingbird::Core::ArenaAllocator arena(8192);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    ASSERT_EQ(result.stylesheet_links.size(), 1u);
    EXPECT_EQ(result.stylesheet_links[0], "/w/load.php?lang=en&modules=startup&only=styles");

    ASSERT_EQ(result.image_links.size(), 1u);
    EXPECT_EQ(result.image_links[0], "/wiki/Special:CentralAutoLogin/start?useformat=desktop&type=1x1&usesul3=1");
}

// The HTML spec's void elements are a closed list of fourteen; this parser knew
// six. A missing one stays on the open-element stack and swallows every later
// sibling as its child. For <base> that was the whole page: it sits in <head>,
// `</head>` cannot pop it, and every body element landed inside a head that
// never renders — a blank page for any site that declares a base URL.
TEST(HtmlParserTest, EveryVoidElementClosesItselfIncludingBaseInHead) {
    std::string_view html =
        "<html><head><base href=\"/\"><title>t</title></head>"
        "<body><p id=\"para\">a<wbr>b</p>"
        "<table id=\"table\"><col><col><tr><td>x</td></tr></table>"
        "<video><source src=\"a.mp4\"><track src=\"a.vtt\"></video>"
        "<object><param name=\"n\" value=\"v\"></object><embed src=\"e.swf\">"
        "<map><area href=\"#a\"></map>"
        "<span id=\"after\">after</span></body></html>";
    Hummingbird::Core::ArenaAllocator arena(16384);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);
    auto* body = body_of(result);
    ASSERT_NE(body, nullptr);

    // The content is in the body, not swallowed by <base> in the head.
    const auto* para = element_by_id(result.dom.get(), "para");
    ASSERT_NE(para, nullptr);
    EXPECT_EQ(para->get_parent(), body);
    EXPECT_EQ(para->get_children().size(), 3u) << "\"a\", <wbr>, \"b\" — the text after <wbr> is not inside it";
    const auto* after = element_by_id(result.dom.get(), "after");
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->get_parent(), body);

    // <col> must not adopt the row that follows it.
    const auto* table = element_by_id(result.dom.get(), "table");
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->get_children().size(), 3u) << "col, col, tr as siblings";

    // And generally: no void element ever has children.
    std::function<void(const Hummingbird::DOM::Node*)> check = [&](const Hummingbird::DOM::Node* node) {
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            if (TagMetadata::is_void_tag(element->get_tag_name())) {
                EXPECT_TRUE(element->get_children().empty()) << "<" << element->get_tag_name() << "> has children";
            }
        }
        for (const auto& child : node->get_children()) check(child.get());
    };
    check(result.dom.get());
    for (std::string_view tag : {"area", "base", "col", "embed", "param", "source", "track", "wbr"}) {
        EXPECT_TRUE(TagMetadata::is_void_tag(tag)) << tag;
    }
}

// Spec "tag open state": only an ASCII letter starts a tag. The tokenizer used
// to accept any alphanumeric — `1<2` opened an element named "2" — and when no
// name followed at all it swallowed everything up to the next '>' as text, so
// `x < y <b>bold</b>` printed "<b>" literally and lost the bold.
TEST(HtmlParserTest, LessThanNotFollowedByALetterIsTextAndKeepsTheMarkupAfterIt) {
    std::string_view html = "<p id=\"p\">1<2 and x < y <b>bold</b> <3</p><p id=\"tail\">end<";
    Hummingbird::Core::ArenaAllocator arena(8192);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    const auto* p = element_by_id(result.dom.get(), "p");
    ASSERT_NE(p, nullptr);
    const auto& children = p->get_children();
    ASSERT_EQ(children.size(), 3u);
    const auto* before = dynamic_cast<const Hummingbird::DOM::Text*>(children[0].get());
    ASSERT_NE(before, nullptr);
    EXPECT_EQ(before->get_text(), "1<2 and x < y ");
    const auto* bold = dynamic_cast<const Hummingbird::DOM::Element*>(children[1].get());
    ASSERT_NE(bold, nullptr);
    EXPECT_EQ(bold->get_tag_name(), TagNames::B);
    const auto* after = dynamic_cast<const Hummingbird::DOM::Text*>(children[2].get());
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->get_text(), " <3");

    // A '<' at the end of the input is text too, rather than silently dropped.
    const auto* tail = element_by_id(result.dom.get(), "tail");
    ASSERT_NE(tail, nullptr);
    ASSERT_EQ(tail->get_children().size(), 1u);
    const auto* tail_text = dynamic_cast<const Hummingbird::DOM::Text*>(tail->get_children()[0].get());
    ASSERT_NE(tail_text, nullptr);
    EXPECT_EQ(tail_text->get_text(), "end<");
}

// Spec "in body": an option or optgroup start tag first pops a current option.
// The unclosed form below is common in hand-written forms; without the pop each
// option nested inside the previous one, and `<select>` — which reads its
// direct option children — saw only the first and lost the selected one.
TEST(HtmlParserTest, AnOptionStartTagClosesTheOpenOption) {
    std::string_view html =
        "<select id=\"s\"><option>A<option selected>B<optgroup label=\"g\"><option>C<option>D</select>"
        "<p id=\"after\">after</p>";
    Hummingbird::Core::ArenaAllocator arena(8192);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    const auto* select = element_by_id(result.dom.get(), "s");
    ASSERT_NE(select, nullptr);
    const auto& options = select->get_children();
    ASSERT_EQ(options.size(), 3u) << "option A, option B, optgroup";
    const auto tag_of = [](const Hummingbird::DOM::Node* node) {
        const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node);
        return element ? element->get_tag_name() : std::string("#text");
    };
    EXPECT_EQ(tag_of(options[0].get()), TagNames::Option);
    EXPECT_EQ(options[0]->get_children().size(), 1u) << "A holds only its own text";
    EXPECT_EQ(tag_of(options[1].get()), TagNames::Option);
    ASSERT_EQ(tag_of(options[2].get()), TagNames::OptGroup);
    EXPECT_EQ(options[2]->get_children().size(), 2u) << "C and D are siblings inside the group";

    const auto* after = element_by_id(result.dom.get(), "after");
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->get_parent(), body_of(result));
}

// DuckDuckGo's bot-check page as our browser received it on 2026-12-11
// (tests/fixtures/ddg/ddg_challenge.html) holds two elements this engine does
// not know, and no others. `<center id="lite_wrapper">` wraps the page: a block
// today, but not centring (T-HTML-PRESENTATIONAL-TAGS-1); the challenge dialog
// inside it is an absolutely positioned flex box and does not depend on it.
// `<iframe name="ifr">` is empty and zero-sized: it is the `target` of
// `#img-form`, an empty form only a script submits, so the challenge form
// (which has no `target`) works without it. `<label>`, which each of the nine
// tiles is, is known since it gained its activation behaviour (S078) and must
// not be reported as unsupported.
TEST(HtmlParserTest, TheDuckDuckGoChallengePageUsesNoUnknownTagButCenterAndIframe) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/ddg/ddg_challenge.html", std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string html((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Hummingbird::Core::ArenaAllocator arena(1 << 20);
    Parser parser(arena, html);
    auto result = parser.parse();
    ASSERT_NE(result.dom, nullptr);

    std::set<std::string> unknown;
    std::size_t labels = 0;
    const std::function<void(const Hummingbird::DOM::Node*)> walk = [&](const Hummingbird::DOM::Node* node) {
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            const std::string& tag = element->get_tag_name();
            if (tag == TagNames::Label) ++labels;
            if (tag != TagNames::Root && !TagMetadata::is_supported_tag(tag)) unknown.insert(tag);
        }
        for (const auto& child : node->get_children()) walk(child.get());
    };
    walk(result.dom.get());

    EXPECT_EQ(labels, 12u) << "nine tiles, the feedback toggle and two instruction labels";
    EXPECT_EQ(unknown, (std::set<std::string>{"center", "iframe"}));
}
