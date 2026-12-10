#include "layout/flow/TextBox.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/flow/TextLayoutUtils.h"
#include "layout/flow/TextMeasurer.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "style/types/ComputedStyle.h"
#include "test_utils/TestGraphicsContext.h"

using Hummingbird::Color;
using Hummingbird::IGraphicsContext;
using Hummingbird::ImageBitmap;
using Hummingbird::TextMetrics;
using Hummingbird::TextStyle;

class FontCaptureContext : public IGraphicsContext {
public:
    void set_viewport(const Hummingbird::Layout::Rect& /*viewport*/) override {}
    void clear(const Color& /*color*/) override {}
    void present() override {}
    void fill_rect(const Hummingbird::Layout::Rect& /*rect*/, const Color& /*color*/) override {}
    void draw_image(Hummingbird::ResourceRef /*image*/, const Hummingbird::Layout::Rect& /*dest*/) override {}
    void draw_image(const ImageBitmap& /*image*/, const Hummingbird::Layout::Rect& /*dest*/) override {}

    TextMetrics measure_text(const std::string& text, const TextStyle& style) override {
        last_font_path = style.font_path;
        constexpr float kAverageCharWidth = 8.0f;
        constexpr float kLineHeight = 16.0f;
        return TextMetrics{static_cast<float>(text.size()) * kAverageCharWidth, kLineHeight};
    }

    void draw_text(const std::string& /*text*/, float /*x*/, float /*y*/, const TextStyle& /*style*/) override {}

    std::string last_font_path;
};

class DrawCaptureContext : public Hummingbird::Test::TestGraphicsContext {
public:
    void draw_text(const std::string& text, float x, float y, const TextStyle& /*style*/) override {
        draws.push_back({text, x, y});
    }

    struct DrawCall {
        std::string text;
        float x = 0.0f;
        float y = 0.0f;
    };

    std::vector<DrawCall> draws;
};

// NOTE: This test requires the font file 'assets/fonts/Roboto-Regular.ttf' to be present.
TEST(TextBoxLayoutTest, SimpleTextMeasurement) {
    // 1. Create a DOM Text node
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Hello");

    // 2. Create a TextBox render object
    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());

    // 3. Layout the text box
    Hummingbird::Layout::Rect bounds = {0, 0, 800, 600};
    Hummingbird::Test::TestGraphicsContext context;
    text_box->layout(context, bounds);

    // 4. Assert dimensions
    // These expected values are approximate and depend on the font rendering.
    // They might need adjustment if the font or rendering backend changes.
    EXPECT_GT(text_box->get_rect().width, 25);
    EXPECT_LT(text_box->get_rect().width, 45);
    EXPECT_GT(text_box->get_rect().height, 10);
    EXPECT_LT(text_box->get_rect().height, 25);
}

TEST(TextBoxLayoutTest, CollapsesWhitespaceInNormalMode) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Hello   \n   world");
    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    Hummingbird::Layout::Rect bounds = {0, 0, 800, 600};
    Hummingbird::Test::TestGraphicsContext context;
    text_box->layout(context, bounds);

    EXPECT_EQ(text_box->rendered_text(), "Hello world");
}

TEST(TextBoxLayoutTest, PreservesWhitespaceInPreMode) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Line1\n  Line2");
    Hummingbird::Css::ComputedStyle pre_style = Hummingbird::Css::default_computed_style();
    pre_style.whitespace = Hummingbird::Css::ComputedStyle::WhiteSpace::Preserve;
    // Manually attach style since StyleEngine isn't invoked in this test.
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(pre_style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    Hummingbird::Layout::Rect bounds = {0, 0, 800, 600};
    Hummingbird::Test::TestGraphicsContext context;

    text_box->layout(context, bounds);
    EXPECT_EQ(text_box->rendered_text(), "Line1\n  Line2");
}

TEST(TextBoxLayoutTest, PreservedTextPaintsPerLineWithoutControlCharacters) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Preformatted\ntext stays\naligned.");
    Hummingbird::Css::ComputedStyle pre_style = Hummingbird::Css::default_computed_style();
    pre_style.whitespace = Hummingbird::Css::ComputedStyle::WhiteSpace::Preserve;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(pre_style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    DrawCaptureContext context;

    // Drive the inline participant path used when <pre> text flows through a
    // block container (this is where the raw run text used to reach painting).
    auto* participant = static_cast<Hummingbird::Layout::IInlineParticipant*>(text_box.get());
    participant->reset_inline_layout();
    participant->measure_inline(context, Hummingbird::Layout::InlineMeasureContext{});
    std::vector<Hummingbird::Layout::InlineRun> runs;
    participant->collect_inline_runs(context, runs);
    ASSERT_EQ(runs.size(), 1u);
    Hummingbird::Layout::InlineFragment fragment;
    fragment.run_index = 0;
    fragment.line_index = 0;
    fragment.rect = {0.0f, 0.0f, runs[0].width, runs[0].height};
    fragment.ascent = runs[0].ascent;
    participant->apply_inline_fragment(0, fragment, runs[0]);
    participant->finalize_inline_layout();
    text_box->paint(context, {0.0f, 0.0f});

    ASSERT_EQ(context.draws.size(), 3u);
    EXPECT_EQ(context.draws[0].text, "Preformatted");
    EXPECT_EQ(context.draws[1].text, "text stays");
    EXPECT_EQ(context.draws[2].text, "aligned.");
    for (const auto& draw : context.draws) {
        EXPECT_EQ(draw.text.find('\n'), std::string::npos);
        EXPECT_EQ(draw.text.find('\r'), std::string::npos);
    }
    // Lines stack vertically.
    EXPECT_LT(context.draws[0].y, context.draws[1].y);
    EXPECT_LT(context.draws[1].y, context.draws[2].y);
}

TEST(TextBoxLayoutTest, SelectsFontByBoldItalicCombination) {
    auto run_case = [](Hummingbird::Css::ComputedStyle style, std::string_view expected_suffix) {
        Hummingbird::Core::ArenaAllocator arena(1024);
        auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Hello");
        dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

        auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
        Hummingbird::Layout::Rect bounds = {0, 0, 800, 600};
        FontCaptureContext context;

        text_box->layout(context, bounds);

        ASSERT_NE(context.last_font_path.find(expected_suffix), std::string::npos);
    };

    auto base = Hummingbird::Css::default_computed_style();

    run_case(base, "Roboto-Regular.ttf");

    auto bold = base;
    bold.weight = Hummingbird::Css::ComputedStyle::FontWeight::Bold;
    run_case(bold, "Roboto-Bold.ttf");

    auto italic = base;
    italic.style = Hummingbird::Css::ComputedStyle::FontStyle::Italic;
    run_case(italic, "Roboto-Italic.ttf");

    auto bold_italic = base;
    bold_italic.weight = Hummingbird::Css::ComputedStyle::FontWeight::Bold;
    bold_italic.style = Hummingbird::Css::ComputedStyle::FontStyle::Italic;
    run_case(bold_italic, "Roboto-BoldItalic.ttf");
}

TEST(TextBoxLayoutTest, IncludesPaddingAndBorderInSize) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Hi");
    auto style = Hummingbird::Css::default_computed_style();
    style.padding.left = 2.0f;
    style.padding.right = 2.0f;
    style.border_width.left = 1.0f;
    style.border_width.right = 1.0f;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    Hummingbird::Layout::Rect bounds = {0, 0, 800, 600};
    Hummingbird::Test::TestGraphicsContext context;

    text_box->layout(context, bounds);

    const auto& rect = text_box->get_rect();
    EXPECT_FLOAT_EQ(rect.width, 16.0f + 6.0f);
}

TEST(TextBoxLayoutTest, AppliesTextTransformDuringLayout) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "mixed Case");
    auto style = Hummingbird::Css::default_computed_style();
    style.text_transform = Hummingbird::Css::ComputedStyle::TextTransform::Uppercase;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    Hummingbird::Layout::Rect bounds = {0, 0, 800, 600};
    Hummingbird::Test::TestGraphicsContext context;
    text_box->layout(context, bounds);

    EXPECT_EQ(text_box->rendered_text(), "MIXED CASE");
}

// --- text-transform over Unicode (T-TEXT-TRANSFORM-UNICODE-1) ---------------
//
// UTF-8 is spelled as byte escapes on purpose (the narrow-literal gotcha: two
// equally mangled literals compare equal), split ("\xC4\x9B" "t") so a
// following hex letter is not read into the escape. The strings are the ones
// seznam.cz rendered wrong: "SVěT", "MAGAZíN", "NeděLe".
namespace {
std::string transformed(std::string_view text, Hummingbird::Css::ComputedStyle::TextTransform transform) {
    auto style = Hummingbird::Css::default_computed_style();
    style.text_transform = transform;
    return Hummingbird::Layout::TextLayoutUtils::build_rendered_text(text, &style);
}
using Transform = Hummingbird::Css::ComputedStyle::TextTransform;
}  // namespace

// ě -> Ě and í -> Í: every byte of a two-byte letter used to go through
// `std::toupper` on its own, which leaves it alone.
TEST(TextTransformTest, UppercaseMapsCzechLetters) {
    EXPECT_EQ(transformed("sv\xC4\x9B" "t", Transform::Uppercase), "SV\xC4\x9A" "T");
    EXPECT_EQ(transformed("MAGAZ\xC3\xAD" "N", Transform::Uppercase), "MAGAZ\xC3\x8D" "N");
    EXPECT_EQ(transformed("\xC5\xA1\xC5\xA5" "astn\xC3\xBD", Transform::Uppercase), "\xC5\xA0\xC5\xA4" "ASTN\xC3\x9D");
}

// FULL mapping, so the output can be longer than the input: ß -> SS.
TEST(TextTransformTest, UppercaseUsesTheFullMappingSoTheTextCanGrow) {
    EXPECT_EQ(transformed("stra\xC3\x9F" "e", Transform::Uppercase), "STRASSE");
}

TEST(TextTransformTest, GreekBothWays) {
    EXPECT_EQ(transformed("\xCE\xB1\xCE\xB2\xCE\xB3 abc", Transform::Uppercase), "\xCE\x91\xCE\x92\xCE\x93 ABC");
    EXPECT_EQ(transformed("\xCE\x91\xCE\x92\xCE\x93 ABC", Transform::Lowercase), "\xCE\xB1\xCE\xB2\xCE\xB3 abc");
}

TEST(TextTransformTest, LowercaseMapsCzechLetters) {
    EXPECT_EQ(transformed("SV\xC4\x9A" "T", Transform::Lowercase), "sv\xC4\x9B" "t");
}

// A word is a run of CODE POINTS: the bytes of "ě" are not word breaks, so the
// "l" after it is not a word start. And a word may START with a two-byte letter.
TEST(TextTransformTest, CapitalizeFindsWordStartsByCodePointNotByByte) {
    EXPECT_EQ(transformed("ned\xC4\x9B" "le", Transform::Capitalize), "Ned\xC4\x9B" "le");
    EXPECT_EQ(transformed("\xC5\xA1\xC5\xA5" "astn\xC3\xBD \xC4\x8D" "tvrtek", Transform::Capitalize),
              "\xC5\xA0\xC5\xA5" "astn\xC3\xBD \xC4\x8C" "tvrtek");
    EXPECT_EQ(transformed("dobr\xC3\xBD den, sv\xC4\x9B" "te", Transform::Capitalize),
              "Dobr\xC3\xBD Den, Sv\xC4\x9B" "te");
    // A no-break space separates words as a space does.
    EXPECT_EQ(transformed("a\xC2\xA0" "b", Transform::Capitalize), "A\xC2\xA0" "B");
}

// CSS Text 3 §2.1: the first letter is titlecased and "other characters are
// unaffected". The byte version lowercased the rest of every word.
TEST(TextTransformTest, CapitalizeNeverTouchesTheRestOfTheWord) {
    EXPECT_EQ(transformed("iPhone", Transform::Capitalize), "IPhone");
    EXPECT_EQ(transformed("hELLO wORLD", Transform::Capitalize), "HELLO WORLD");
    // Titlecase, not uppercase, and full: a word-initial ß is "Ss". This
    // DIFFERS FROM CHROME on purpose (Chrome 157 leaves "ße"): §2.1 asks for the
    // Unicode titlecase mapping, and SpecialCasing's titlecase of ß is "Ss".
    EXPECT_EQ(transformed("\xC3\x9F" "e", Transform::Capitalize), "Sse");
}

// Word boundaries as Chrome draws them (Chrome 157, S035 review): an
// apostrophe or middle dot BETWEEN letters stays inside the word, `_` is part
// of a word, and a hyphen, bracket, `.` or `:` ends one.
TEST(TextTransformTest, CapitalizeKeepsAnApostropheInsideTheWord) {
    EXPECT_EQ(transformed("don't stop-me (now) e.g.", Transform::Capitalize), "Don't Stop-Me (Now) E.G.");
    EXPECT_EQ(transformed("'quoted'", Transform::Capitalize), "'Quoted'");
    EXPECT_EQ(transformed("hello.world foo_bar a\xC2\xB7" "b x:y", Transform::Capitalize),
              "Hello.World Foo_bar A\xC2\xB7" "b X:Y");
}

// Digits are word characters, so a word that starts with one has no letter to
// capitalize after it (UAX #29: "3d" is one word).
TEST(TextTransformTest, CapitalizeTreatsDigitsAsPartOfTheWord) {
    EXPECT_EQ(transformed("3d tisk", Transform::Capitalize), "3d Tisk");
}

// Through the real box, where the length change has to survive line building:
// "ß" -> "SS" makes the drawn text one byte longer than the DOM text.
TEST(TextTransformTest, ATextBoxDrawsTheMappedText) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "stra\xC3\x9F" "e sv\xC4\x9B" "t");
    auto style = Hummingbird::Css::default_computed_style();
    style.text_transform = Transform::Uppercase;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    Hummingbird::Test::TestGraphicsContext context;
    text_box->layout(context, Hummingbird::Layout::Rect{0, 0, 800, 600});

    EXPECT_EQ(text_box->rendered_text(), "STRASSE SV\xC4\x9A" "T");
}

TEST(TextBoxLayoutTest, UsesTextOverflowEllipsisForNoWrap) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "This is a long single-line sentence.");
    auto style = Hummingbird::Css::default_computed_style();
    style.whitespace = Hummingbird::Css::ComputedStyle::WhiteSpace::NoWrap;
    style.text_overflow = Hummingbird::Css::ComputedStyle::TextOverflow::Ellipsis;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    DrawCaptureContext context;
    text_box->layout(context, {{0, 0, 80, 40}});
    text_box->paint_self(context, {0.0f, 0.0f});

    ASSERT_FALSE(context.draws.empty());
    const auto& drawn = context.draws.back().text;
    EXPECT_NE(drawn.find("..."), std::string::npos);
}

TEST(TextBoxLayoutTest, BreakWordWrapIncreasesLineCountForLongWords) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "SupercalifragilisticexpialidociousWord");
    auto style = Hummingbird::Css::default_computed_style();
    style.word_wrap = Hummingbird::Css::ComputedStyle::WordWrap::BreakWord;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    Hummingbird::Test::TestGraphicsContext context;
    text_box->layout(context, {{0, 0, 80, 400}});

    EXPECT_GT(text_box->get_rect().height, style.font_size);
}

TEST(TextBoxLayoutTest, AppliesTextIndentToFirstLinePaint) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "Indent me");
    auto style = Hummingbird::Css::default_computed_style();
    style.text_indent = 12.0f;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    DrawCaptureContext context;
    text_box->layout(context, {{0, 0, 400, 80}});
    text_box->paint_self(context, {0.0f, 0.0f});

    ASSERT_FALSE(context.draws.empty());
    EXPECT_GE(context.draws.front().x, 0.0f);
}

// ---------------------------------------------------------------------------
// T-TEXT-WRAP-LEADING-SPACE-1: a wrapped line never starts with a space.
//
// The paragraphs are novinky.cz's, verbatim, no-break spaces included (the
// article "Masivní a obří. Zahraniční média si všímají demonstrace na Letné",
// 2026-11-15). The live page drew " na kritiku" and " 19:59": the line
// builder wrapped BEFORE a space that did not fit, so the space moved to the
// next line and pushed its first word right. CSS Text 3 §4.1.3: the space
// hangs at the end of its line, and a collapsible space at either end of a
// line takes no room.
// ---------------------------------------------------------------------------
namespace {

// Lays out `<p>text</p>` through the real pipeline (CSS parser, cascade, tree
// builder, block layout) in a viewport `width` wide and paints it.
struct WrappedParagraph {
    Hummingbird::Core::ArenaAllocator arena{8192};
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Element> body;
    std::unique_ptr<Hummingbird::Layout::RenderObject> root;
    DrawCaptureContext context;

    WrappedParagraph(std::string_view text, std::string_view css) {
        body = Hummingbird::DOM::DomFactory::create_element(arena, "body");
        auto p = Hummingbird::DOM::DomFactory::create_element(arena, "p");
        p->append_child(Hummingbird::DOM::DomFactory::create_text(arena, text));
        body->append_child(std::move(p));
        Hummingbird::Css::Parser parser(std::string("body, p { margin: 0; padding: 0; } ") + std::string(css));
        auto sheet = parser.parse();
        Hummingbird::Css::StyleEngine engine;
        engine.apply(sheet, body.get());
        root = Hummingbird::Layout::TreeBuilder().build(body.get());
    }

    void layout_and_paint(float width) {
        context.draws.clear();
        root->layout(context, Hummingbird::Layout::Rect{0, 0, width, 2000});
        root->paint(context, {0.0f, 0.0f});
    }

    // The drawn words (spaces left out) of each line, top to bottom.
    std::vector<std::vector<DrawCaptureContext::DrawCall>> lines() const {
        std::vector<std::vector<DrawCaptureContext::DrawCall>> out;
        std::vector<float> ys;
        for (const auto& draw : context.draws) {
            if (draw.text == " ") continue;
            auto at = std::find(ys.begin(), ys.end(), draw.y);
            if (at == ys.end()) {
                ys.push_back(draw.y);
                out.emplace_back();
                at = ys.end() - 1;
            }
            out[static_cast<size_t>(at - ys.begin())].push_back(draw);
        }
        return out;
    }

    // Where `word` ends when drawn, by the same measurement the layout used.
    float end_of(std::string_view word) {
        for (const auto& draw : context.draws) {
            if (draw.text == word) {
                return draw.x + context.measure_text(draw.text, {}).width;
            }
        }
        return -1.0f;
    }
};

// Each line's leftmost word, and its x.
float leftmost_word_x(const std::vector<DrawCaptureContext::DrawCall>& line) {
    float x = line.front().x;
    for (const auto& draw : line) x = std::min(x, draw.x);
    return x;
}

float rightmost_word_end(const std::vector<DrawCaptureContext::DrawCall>& line, IGraphicsContext& context) {
    float end = 0.0f;
    for (const auto& draw : line) end = std::max(end, draw.x + context.measure_text(draw.text, {}).width);
    return end;
}

// The texts are the page's, verbatim. The page's computed style (the 664px
// column, the byline's width) is NOT: the trigger is geometric -- a word that
// ends within a space's width of the edge -- and under the test font that
// happens at a different width, so each test derives its edge from the
// measured words instead (S047, review nit 3).
//
// The novinky.cz perex, `<p data-dot="ogm-article-perex">`.
constexpr std::string_view kNovinkyPerex =
    "Nedělní demonstrace na podporu veřejnoprávních médií má ohlasy v\xC2\xA0zahraničí. S\xC2\xA0odkazem na "
    "organizátory píší o\xC2\xA0statisících účastníků a\xC2\xA0poukazují na kritiku změny financování České "
    "televize (ČT) a\xC2\xA0Českého rozhlasu (ČRo).";

// The article's `<time>`, in the narrow byline column it wrapped in.
constexpr std::string_view kNovinkyDate =
    "Dnes 15.\xC2\xA0"
    "11., 19:59";

}  // namespace

TEST(TextWrapTest, AWrappedLineOfTheNovinkyPerexStartsAtTheLeftEdge) {
    WrappedParagraph page(kNovinkyPerex, "");
    // Put the right edge just past "poukazují", closer than one space's width:
    // the case where the space after it does not fit.
    page.layout_and_paint(4000.0f);
    const float edge = page.end_of("a\xC2\xA0poukazují") + 2.0f;
    ASSERT_GT(edge, 2.0f) << "the perex did not paint 'a poukazují' as one word";

    page.layout_and_paint(edge);
    const auto lines = page.lines();
    ASSERT_GE(lines.size(), 2u);
    for (size_t i = 0; i < lines.size(); ++i) {
        EXPECT_FLOAT_EQ(leftmost_word_x(lines[i]), 0.0f)
            << "line " << i << " starting with '" << lines[i].front().text << "' is pushed right by a space";
    }
    EXPECT_EQ(lines[1].front().text, "na") << "the break is after 'poukazují'";
}

TEST(TextWrapTest, TheNovinkyDateWrapsWithoutALeadingSpace) {
    WrappedParagraph page(kNovinkyDate, "");
    page.layout_and_paint(4000.0f);
    const float edge = page.end_of(
                           "15.\xC2\xA0"
                           "11.,") -
                       page.end_of("Dnes") - page.context.measure_text(" ", {}).width + 2.0f;

    page.layout_and_paint(edge);
    const auto lines = page.lines();
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[2].front().text, "19:59");
    for (size_t i = 0; i < lines.size(); ++i) {
        EXPECT_FLOAT_EQ(leftmost_word_x(lines[i]), 0.0f) << "line " << i << " is pushed right by a space";
    }
}

// The other end of the same rule: the space a wrapped line ends with takes no
// room, so right-aligned text puts its last word at the edge, not a space's
// width short of it.
TEST(TextWrapTest, RightAlignedWrappedLinesEndAtTheEdge) {
    WrappedParagraph page(kNovinkyPerex, "p { text-align: right; }");
    constexpr float kWidth = 300.0f;
    page.layout_and_paint(kWidth);
    const auto lines = page.lines();
    ASSERT_GE(lines.size(), 3u);
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
        EXPECT_FLOAT_EQ(rightmost_word_end(lines[i], page.context), kWidth)
            << "line " << i << " ends a trailing space short of the edge";
    }
}

// ---------------------------------------------------------------------------
// T-TEXT-MISSING-SPACES-1, cause (a): whitespace-only text between two inline
// boxes is a word space (CSS Text 3 §4.1.1); only where no line would show it
// does it make no box. The markup goes through the real HTML parser, since the
// whole defect is about which text nodes the parser's output turns into boxes.
// ---------------------------------------------------------------------------
namespace {

struct ParsedPage {
    Hummingbird::Core::ArenaAllocator arena{1 << 16};
    Hummingbird::Html::Parser::Result parsed;
    std::unique_ptr<Hummingbird::Layout::RenderObject> root;
    DrawCaptureContext context;

    explicit ParsedPage(std::string_view html, std::string_view css = "", float width = 1000.0f)
        : parsed(Hummingbird::Html::Parser(arena, html).parse()) {
        Hummingbird::Css::Parser parser(std::string("body, p, h3, div { margin: 0; padding: 0; } ") +
                                        std::string(css));
        auto sheet = parser.parse();
        Hummingbird::Css::StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
        root = Hummingbird::Layout::TreeBuilder().build(parsed.dom.get());
        root->layout(context, Hummingbird::Layout::Rect{0, 0, width, 2000});
        root->paint(context, {0.0f, 0.0f});
    }

    const DrawCaptureContext::DrawCall& draw_of(std::string_view word) const {
        static const DrawCaptureContext::DrawCall missing{"<missing>", -1000.0f, -1000.0f};
        for (const auto& draw : context.draws) {
            if (draw.text == word) return draw;
        }
        // Text under `overflow-wrap: break-word | anywhere` paints one draw per
        // character: the word is then a run of consecutive draws on one line.
        for (size_t first = 0; first < context.draws.size(); ++first) {
            std::string joined;
            for (size_t i = first; i < context.draws.size() && joined.size() < word.size(); ++i) {
                if (context.draws[i].y != context.draws[first].y) break;
                joined += context.draws[i].text;
            }
            if (joined == word) return context.draws[first];
        }
        return missing;
    }
    float x_of(std::string_view word) const { return draw_of(word).x; }
    float y_of(std::string_view word) const { return draw_of(word).y; }
};

// The test font is a fixed width per BYTE, so from two words on one line whose
// separation is known the width of one byte follows, and with it the gap
// between any other two.
constexpr float kSlack = 0.01f;  // positions are sums of float advances

float gap_after(const ParsedPage& page, std::string_view word, std::string_view next, float byte_width) {
    return page.x_of(next) - page.x_of(word) - static_cast<float>(word.size()) * byte_width;
}

}  // namespace

// search.seznam.cz, the first result's title for "počasí praha", verbatim (the
// link's long attributes shortened to the ones that select or style): the page
// read "Předpověď počasíPraha po minutě".
TEST(InterElementSpaceTest, TheSeznamSearchTitleKeepsTheSpaceBetweenItsHighlightedWords) {
    ParsedPage page(
        "<h3><a tabindex=\"0\" class=\"cbf6a627c23\" data-e-a=\"heading\" "
        "href=\"https://www.meteocentrum.cz/predpoved-pocasi/praha\"><span>P\xC5\x99" "edpov\xC4\x9B\xC4\x8F "
        "<b class=sec>po\xC4\x8D" "as\xC3\xAD</b> <b class=sec>Praha</b> po minut\xC4\x9B</span></a></h3>",
        ".cbf6a627c23{color:inherit;cursor:pointer;text-decoration:none}");
    // "Praha" and "po" are separated by a space INSIDE a text node, which
    // always worked: 5 bytes and a space.
    const float byte_width = (page.x_of("po") - page.x_of("Praha")) / 6.0f;
    ASSERT_GT(byte_width, 0.0f);
    EXPECT_FLOAT_EQ(page.y_of("Praha"), page.y_of("po\xC4\x8D" "as\xC3\xAD"));
    EXPECT_NEAR(gap_after(page, "po\xC4\x8D" "as\xC3\xAD", "Praha", byte_width), byte_width, kSlack)
        << "one space between </b> and <b>";
}

// The same pair in the result's description (`div.e69e8d > span`), with its
// rule, and the URL line where the two <b> are separated by "/" and must stay
// tight.
TEST(InterElementSpaceTest, TheSeznamSearchSnippetAndUrlLine) {
    ParsedPage page(
        "<span class=\"a57efd\">/predpoved-<b class=sec>pocasi</b>/<b class=sec>praha</b></span>"
        "<div class=\"e69e8d\"><span>P\xC5\x99" "esn\xC3\xA1 p\xC5\x99" "edpov\xC4\x9B\xC4\x8F "
        "<b class=sec>po\xC4\x8D" "as\xC3\xAD</b> <b class=sec>Praha</b>  - spolehliv\xC3\xA9 po\xC4\x8D" "as\xC3\xAD "
        "po hodin\xC4\x9B  a nowcasting.</span></div>",
        ".e69e8d{color:#666;font-size:1.4rem;line-height:2rem;overflow-wrap:break-word;overflow-wrap:anywhere}");
    const float url_byte = (page.x_of("praha") - page.x_of("/")) / 1.0f;
    EXPECT_NEAR(page.x_of("/") - page.x_of("pocasi"), 6.0f * url_byte, kSlack) << "no space appears around '/'";

    const float byte_width = (page.x_of("-") - page.x_of("Praha")) / 6.0f;
    ASSERT_GT(byte_width, 0.0f);
    EXPECT_NEAR(gap_after(page, "po\xC4\x8D" "as\xC3\xAD", "Praha", byte_width), byte_width, kSlack);
}

// Gutenberg's probe for the ticket.
TEST(InterElementSpaceTest, GutenbergsProbeReadsWithAllItsSpaces) {
    ParsedPage page("<p>A: <span>One <b class=sec>two</b> <b class=sec>three</b> four</span></p>");
    const float byte_width = (page.x_of("One") - page.x_of("A:")) / 3.0f;
    ASSERT_GT(byte_width, 0.0f);
    EXPECT_NEAR(gap_after(page, "One", "two", byte_width), byte_width, kSlack);
    EXPECT_NEAR(gap_after(page, "two", "three", byte_width), byte_width, kSlack);
    EXPECT_NEAR(gap_after(page, "three", "four", byte_width), byte_width, kSlack);
}

// Spaces from different nodes collapse to ONE (S047 nit 4), an absolutely
// positioned box between two words does not eat their space, and two
// whitespace nodes around a comment are one space.
TEST(InterElementSpaceTest, SpacesFromSeveralNodesAreOneSpace) {
    ParsedPage page(
        "<p>x <b>a </b> <i> b</i> <u>c</u> <span style=\"position:absolute\">g</span> <u>d</u> <!-- note --> "
        "<u>e</u></p>");
    const float byte_width = (page.x_of("a") - page.x_of("x")) / 2.0f;
    ASSERT_GT(byte_width, 0.0f);
    EXPECT_NEAR(gap_after(page, "a", "b", byte_width), byte_width, kSlack) << "three spaces in the source";
    EXPECT_NEAR(gap_after(page, "b", "c", byte_width), byte_width, kSlack);
    EXPECT_NEAR(gap_after(page, "c", "d", byte_width), byte_width, kSlack) << "across an absolute box";
    EXPECT_NEAR(gap_after(page, "d", "e", byte_width), byte_width, kSlack) << "across a comment";
}

// A float between two words: the whitespace on its two sides is ONE space box,
// kept before the float. Counted rather than measured, because a float in the
// middle of a line still ends that line in this engine (so does plain text
// around one; not this ticket), which leaves no gap to measure.
TEST(InterElementSpaceTest, WhitespaceAroundAFloatIsOneSpaceBox) {
    const auto spaces = [](const ParsedPage& page) {
        size_t count = 0;
        for (const auto& draw : page.context.draws) count += draw.text == " " ? 1u : 0u;
        return count;
    };
    ParsedPage both("<p><u>c</u> <span style=\"float:right\">f</span> <u>d</u></p>");
    ParsedPage before("<p><u>c</u> <span style=\"float:right\">f</span><u>d</u></p>");
    ParsedPage after("<p><u>c</u><span style=\"float:right\">f</span> <u>d</u></p>");
    ParsedPage none("<p><u>c</u><span style=\"float:right\">f</span><u>d</u></p>");
    EXPECT_EQ(spaces(both), 1u);
    EXPECT_EQ(spaces(before), 1u);
    EXPECT_EQ(spaces(after), 1u);
    EXPECT_EQ(spaces(none), 0u);
}

// Two inline-blocks with whitespace between them sit a space apart, the gap
// every inline-block menu on the web has.
TEST(InterElementSpaceTest, InlineBlocksAreASpaceApart) {
    const std::string_view css = "span { display: inline-block; }";
    ParsedPage apart("<p>x y <span>one</span> <span>two</span></p>", css);
    ParsedPage tight("<p>x y <span>one</span><span>two</span></p>", css);
    const float byte_width = (apart.x_of("y") - apart.x_of("x")) / 2.0f;
    ASSERT_GT(byte_width, 0.0f);
    EXPECT_NEAR(apart.x_of("two") - tight.x_of("two"), byte_width, kSlack);
}

// A kept space is an ordinary collapsible space: at a wrap it hangs, and the
// next line starts at the edge.
TEST(InterElementSpaceTest, ASpaceBetweenElementsNeverStartsALine) {
    ParsedPage wide("<p><b>po\xC4\x8D" "as\xC3\xAD</b> <b>Praha</b></p>");
    const float byte_width = (wide.x_of("Praha") - wide.x_of("po\xC4\x8D" "as\xC3\xAD")) / 9.0f;
    ParsedPage narrow("<p><b>po\xC4\x8D" "as\xC3\xAD</b> <b>Praha</b></p>", "", 8.5f * byte_width);
    EXPECT_GT(narrow.y_of("Praha"), narrow.y_of("po\xC4\x8D" "as\xC3\xAD")) << "the fixture must wrap";
    EXPECT_FLOAT_EQ(narrow.x_of("Praha"), 0.0f);
}

// Where no line would show it, whitespace still makes no box. Each page is
// compared with the same markup minus the whitespace.
TEST(InterElementSpaceTest, WhitespaceThatNoLineShowsStillMakesNoBox) {
    struct Case {
        const char* what;
        const char* spaced;
        const char* tight;
        const char* css;
    };
    const Case cases[] = {
        {"between blocks", "<div>one</div> <div>two</div> <p>last</p>", "<div>one</div><div>two</div><p>last</p>", ""},
        {"between an inline and a block", "<div><b>one</b> <div>two</div> <b>last</b></div>",
         "<div><b>one</b><div>two</div><b>last</b></div>", ""},
        {"at the ends of a block", "<div> <b>one</b> </div><p> <i>two</i> </p><p>last</p>",
         "<div><b>one</b></div><p><i>two</i></p><p>last</p>", ""},
        {"between flex items", "<div class=f> <span>one</span> <span>two</span> </div><p>last</p>",
         "<div class=f><span>one</span><span>two</span></div><p>last</p>", ".f { display: flex; }"},
        {"between inline-flex items", "<div class=f> <span>one</span> <span>two</span> </div><p>last</p>",
         "<div class=f><span>one</span><span>two</span></div><p>last</p>", ".f { display: inline-flex; }"},
        {"between grid items", "<div class=g> <span>one</span> <span>two</span> </div><p>last</p>",
         "<div class=g><span>one</span><span>two</span></div><p>last</p>",
         ".g { display: grid; grid-template-columns: 100px 100px; }"},
        {"between table rows and cells",
         "<table> <tr> <td>one</td> <td>two</td> </tr> <tr> <td>three</td> </tr> </table><p>last</p>",
         "<table><tr><td>one</td><td>two</td></tr><tr><td>three</td></tr></table><p>last</p>", ""},
        {"between two EMPTY inlines, which must not open a line",
         "<div>one</div><div><a id=x></a> <a id=y></a></div><div>two</div><p>last</p>",
         "<div>one</div><div><a id=x></a><a id=y></a></div><div>two</div><p>last</p>", ""},
    };
    for (const auto& c : cases) {
        ParsedPage spaced(c.spaced, c.css);
        ParsedPage tight(c.tight, c.css);
        for (const char* word : {"one", "two", "last"}) {
            ASSERT_GT(tight.x_of(word), -1000.0f) << c.what << ": '" << word << "' was not painted";
            EXPECT_FLOAT_EQ(spaced.x_of(word), tight.x_of(word)) << c.what << ": x of '" << word << "'";
            EXPECT_FLOAT_EQ(spaced.y_of(word), tight.y_of(word)) << c.what << ": y of '" << word << "'";
        }
    }
}

// T-TEXT-MISSING-SPACES-1: `letter-spacing` follows every character, the last
// one of a word and the space included. The case is seznamzpravy.cz's author
// line as the cascade computed it: `<span class="f_gy"><a>Radek Kedroň</a>`
// under `.f_gx { font-size: .75rem; font-weight: 600; letter-spacing: 1.8px;
// line-height: 1rem; text-transform: uppercase }` (the Montserrat webfont is
// left out: the defect is in the spacing, not the face). Spacing only BETWEEN
// a run's characters lost two of them at every word gap, 3px where Chrome has
// 6.6px, and the live page read "RADEKKEDROŇ".
TEST(TextBoxLayoutTest, LetterSpacingFollowsTheLastLetterOfAWordAndTheSpace) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = Hummingbird::DOM::DomFactory::create_element(arena, "body");
    auto div = Hummingbird::DOM::DomFactory::create_element(arena, "div");
    div->set_attribute("class", "f_gx");
    auto span = Hummingbird::DOM::DomFactory::create_element(arena, "span");
    span->set_attribute("class", "f_gy");
    auto link = Hummingbird::DOM::DomFactory::create_element(arena, "a");
    link->append_child(Hummingbird::DOM::DomFactory::create_text(arena, "Radek Kedro\xC5\x88"));
    span->append_child(std::move(link));
    div->append_child(std::move(span));
    body->append_child(std::move(div));

    Hummingbird::Css::Parser parser(
        "body, div { margin: 0; padding: 0; } "
        ".f_gx { font-size: .75rem; font-weight: 600; letter-spacing: 1.8px; line-height: 1rem; "
        "text-transform: uppercase; }");
    auto sheet = parser.parse();
    Hummingbird::Css::StyleEngine engine;
    engine.apply(sheet, body.get());
    auto root = Hummingbird::Layout::TreeBuilder().build(body.get());
    ASSERT_NE(root, nullptr);

    DrawCaptureContext context;
    root->layout(context, Hummingbird::Layout::Rect{0, 0, 1280, 800});
    root->paint(context, {0.0f, 0.0f});

    // Letter-spaced text is drawn a character at a time: R A D E K, the
    // space, K E D R O Ň.
    ASSERT_EQ(context.draws.size(), 12u);
    ASSERT_EQ(context.draws[4].text, "K");
    ASSERT_EQ(context.draws[5].text, " ");
    ASSERT_EQ(context.draws[6].text, "K");
    Hummingbird::TextStyle twelve_px;
    twelve_px.font_size = 12.0f;
    const float k_width = context.measure_text("K", twelve_px).width;
    const float space_width = context.measure_text(" ", twelve_px).width;
    const float gap = context.draws[6].x - (context.draws[4].x + k_width);
    EXPECT_FLOAT_EQ(gap, 1.8f + space_width + 1.8f)
        << "the gap between the words is the spacing after K, the space, and the spacing after it";
    // Inside a word nothing changes: one spacing between two letters.
    EXPECT_FLOAT_EQ(context.draws[1].x - (context.draws[0].x + context.measure_text("R", twelve_px).width), 1.8f);
}

// One rule, one place: cutting text to a width and measuring the piece that was
// cut go through the same walk, so they cannot disagree about where the letter
// spacing goes (the rule used to live in four loops, T-REFACTOR-LETTER-SPACING-
// WIDTH-1). The test font is 8px per BYTE at 16px, so "ň" is 16px wide; with
// 2px spacing "aňb" advances 10 + 18 + 10.
TEST(TextMeasurerTest, CuttingAndMeasuringAgreeAndNeverSplitACharacter) {
    Hummingbird::Test::TestGraphicsContext context;
    TextStyle style;
    style.font_size = 16.0f;
    Hummingbird::Layout::TextMeasurer measurer(context, style, 2.0f);
    const std::string text = "a\xC5\x88" "b";

    EXPECT_FLOAT_EQ(measurer.measure(text), 38.0f);
    EXPECT_FLOAT_EQ(measurer.measure(" "), 10.0f) << "a space is followed by its spacing too";
    EXPECT_EQ(measurer.fit_prefix(text, 9.9f), 0u);
    EXPECT_EQ(measurer.fit_prefix(text, 10.0f), 1u);
    EXPECT_EQ(measurer.fit_prefix(text, 27.9f), 1u) << "the two-byte character fits whole or not at all";
    EXPECT_EQ(measurer.fit_prefix(text, 28.0f), 3u);
    EXPECT_EQ(measurer.fit_prefix(text, 1000.0f), text.size());
    for (float width : {0.0f, 12.0f, 30.0f, 38.0f}) {
        EXPECT_LE(measurer.measure(text.substr(0, measurer.fit_prefix(text, width))), width);
    }
}

namespace {

// The painted text line by line: every draw at or right of `min_x`, grouped by
// its y, runs of spaces collapsed and the ends trimmed. A text under
// `word-wrap: break-word` paints one draw per character, so the lines are the
// only place its words can be read back.
std::vector<std::string> painted_lines(const ParsedPage& page, float min_x = 0.0f) {
    std::vector<std::pair<float, std::string>> rows;
    for (const auto& draw : page.context.draws) {
        if (draw.x < min_x - kSlack) continue;
        auto row = std::find_if(rows.begin(), rows.end(),
                                [&](const auto& candidate) { return std::abs(candidate.first - draw.y) < 0.5f; });
        if (row == rows.end()) {
            rows.push_back({draw.y, ""});
            row = rows.end() - 1;
        }
        row->second += draw.text;
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> lines;
    for (const auto& row : rows) {
        std::string line;
        for (char c : row.second) {
            if (c == ' ' && (line.empty() || line.back() == ' ')) continue;
            line.push_back(c);
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
    }
    return lines;
}

std::string joined(const std::vector<std::string>& lines) {
    std::string text;
    for (const auto& line : lines) {
        if (!text.empty()) text.push_back(' ');
        text += line;
    }
    return text;
}

const Hummingbird::Layout::RenderObject* box_with_id(const Hummingbird::Layout::RenderObject* node,
                                                     std::string_view id) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node->get_dom_node())) {
        if (const auto* attr = element->find_attribute("id"); attr && *attr == id) return node;
    }
    for (const auto& child : node->get_children()) {
        if (const auto* found = box_with_id(child.get(), id)) return found;
    }
    return nullptr;
}

}  // namespace

// The reported case (T-TEXT-BREAK-WORD-MID-WORD-1): the weather card on
// search.seznam.cz/?q=po%C4%8Das%C3%AD+praha. Markup, rules and computed styles
// as in FlexItemBaseSizeTest.TheSeznamWeatherSentenceTakesTheWidthItsFlexContainerHas
// (served markup verbatim; `.def944`, `.c8168c`, `.c8168c>span` as reported;
// the rest from `HB_DEBUG_LAYOUT_DUMP=def944` on the live page).
//
// `.c8168c>span{word-wrap:break-word}` made every character its own run, so
// each line ended wherever it filled: the live page read "... Bio předp" /
// "ověď hlásí ...". The property allows a break inside a word only when the
// word cannot fit on a line of its own (CSS Text 3 §5.5); no word here is that
// long, so every line ends at a space, as in Chrome.
TEST(BreakWordTest, TheSeznamWeatherSentenceWrapsAtItsSpaces) {
    ParsedPage page(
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
        ".c8168c>span{word-wrap:break-word;font-size:1.4rem;line-height:2rem;white-space:normal}",
        1280.0f);

    // The sentence column starts right of the icon (128) and the temperature
    // column (100 + 48 of margin), after the card's 12px padding.
    const auto lines = painted_lines(page, 12.0f + 128.0f + 148.0f);
    ASSERT_GE(lines.size(), 3u) << "the sentence does not fit on one 366px line";
    EXPECT_EQ(joined(lines),
              "Skoro zata\xC5\xBE" "eno, siln\xC3\xBD d\xC3\xA9\xC5\xA1\xC5\xA5, denn\xC3\xAD teploty v rozmez\xC3\xAD "
              "4 a\xC5\xBE 5 \xC2\xB0" "C. Od jihoz\xC3\xA1padu bude foukat dosti \xC4\x8D" "erstv\xC3\xBD v\xC3\xADtr. "
              "Bio p\xC5\x99" "edpov\xC4\x9B\xC4\x8F hl\xC3\xA1s\xC3\xAD stupe\xC5\x88 1 - m\xC3\xADrnou "
              "z\xC3\xA1t\xC4\x9B\xC5\xBE.")
        << "joining the lines with a space gives the sentence back only if every line ends at one of its spaces";
    // 7px per byte at 14px; the column is 366px.
    for (const auto& line : lines) {
        EXPECT_LE(static_cast<float>(line.size()) * 7.0f, 366.0f + 1.5f) << line;
    }
}

// The rule itself. The test font is 8px per byte at 16px, so the 100px box
// holds twelve characters.
TEST(BreakWordTest, AWordIsSplitOnlyWhenItIsLongerThanAWholeLine) {
    // "bbbbbbbbbb" does not fit after "aaaa " but fits a line: it moves down
    // whole, and "cc" (which would make 13) follows on the next line.
    ParsedPage fits("<div style=\"width:100px;word-wrap:break-word\">aaaa bbbbbbbbbb cc</div>");
    EXPECT_EQ(painted_lines(fits), (std::vector<std::string>{"aaaa", "bbbbbbbbbb", "cc"}));

    // Twenty characters fit no line. The word still starts on a line of its
    // own ("there are no otherwise-acceptable break points in the line" is not
    // true of the line "aa" is on), fills it, and its remainder shares a line
    // with what follows.
    ParsedPage longer("<div style=\"width:100px;word-wrap:break-word\">aa Supercalifragilistic bb</div>");
    EXPECT_EQ(painted_lines(longer), (std::vector<std::string>{"aa", "Supercalifra", "gilistic bb"}));

    // Without the property the long word overflows instead.
    ParsedPage normal("<div style=\"width:100px\">aa Supercalifragilistic bb</div>");
    EXPECT_EQ(painted_lines(normal), (std::vector<std::string>{"aa", "Supercalifragilistic", "bb"}));

    // A `white-space: nowrap` inline is still never broken.
    ParsedPage nowrap(
        "<div style=\"width:100px;word-wrap:break-word\">aa <span style=\"white-space:nowrap\">Supercalifragilistic"
        "</span> bb</div>");
    EXPECT_EQ(painted_lines(nowrap), (std::vector<std::string>{"aa", "Supercalifragilistic", "bb"}));
}

// `overflow-wrap: break-word` does not affect min-content (CSS Text 3 §5.5:
// "soft wrap opportunities introduced by the word break are not considered when
// calculating min-content intrinsic sizes"). Printed on the live weather card
// before the fix: `floor=12.2773` for the sentence, one character. A flex
// item's automatic minimum is its min-content width, so in a 100px row this
// item stays as wide as its longest word (20 characters, 160px) and overflows,
// with every word whole.
TEST(BreakWordTest, MinContentIsTheLongestWordNotOneCharacter) {
    ParsedPage page(
        "<div style=\"display:flex;width:100px\"><div id=\"item\" style=\"word-wrap:break-word\">alpha "
        "Supercalifragilistic beta</div></div>");
    const auto* item = box_with_id(page.root.get(), "item");
    ASSERT_NE(item, nullptr);
    EXPECT_FLOAT_EQ(item->get_rect().width, 160.0f);
    EXPECT_EQ(painted_lines(page), (std::vector<std::string>{"alpha", "Supercalifragilistic", "beta"}));

    // The same answer from a table: the column cannot be squeezed below the
    // longest word.
    ParsedPage table(
        "<table style=\"width:10px;border-collapse:collapse\"><tr><td id=\"cell\" style=\"padding:0;"
        "word-wrap:break-word\">alpha Supercalifragilistic beta</td></tr></table>");
    const auto* cell = box_with_id(table.root.get(), "cell");
    ASSERT_NE(cell, nullptr);
    EXPECT_FLOAT_EQ(cell->get_rect().width, 160.0f);
}

// T-CSS-OVERFLOW-WRAP-1, layout half. `overflow-wrap: anywhere` breaks a word
// exactly as `break-word` does (only one that fits no line), and differs in
// one thing: its break opportunities DO count for min-content (CSS Text 3
// §5.5), so the narrowest such a box can be is one character. Before this,
// layout knew `break-word` only and `anywhere` laid out as `normal`. The rule
// is search.seznam.cz's result snippet, verbatim.
TEST(BreakWordTest, AnywhereBreaksLikeBreakWordAndCountsForMinContent) {
    const char* rule =
        ".e69e8d{color:#666;font-size:16px;line-height:2rem;overflow-wrap:break-word;overflow-wrap:anywhere}";
    ParsedPage fits("<div class=\"e69e8d\" style=\"width:100px\"><span>aaaa bbbbbbbbbb cc</span></div>", rule);
    EXPECT_EQ(painted_lines(fits), (std::vector<std::string>{"aaaa", "bbbbbbbbbb", "cc"}))
        << "a word that fits a line is never cut";
    ParsedPage longer("<div class=\"e69e8d\" style=\"width:100px\"><span>aa Supercalifragilistic bb</span></div>",
                      rule);
    EXPECT_EQ(painted_lines(longer), (std::vector<std::string>{"aa", "Supercalifra", "gilistic bb"}));

    // The difference. The same flex row as `MinContentIsTheLongestWord...`:
    // there the item stayed 160px (its longest word) and overflowed the 100px
    // row; an `anywhere` item's minimum is one character, so it shrinks to the
    // row and the long word is cut to fit it.
    ParsedPage page(
        "<div style=\"display:flex;width:100px\"><div id=\"item\" class=\"e69e8d\">alpha "
        "Supercalifragilistic beta</div></div>",
        rule);
    const auto* item = box_with_id(page.root.get(), "item");
    ASSERT_NE(item, nullptr);
    EXPECT_FLOAT_EQ(item->get_rect().width, 100.0f);
    EXPECT_EQ(painted_lines(page), (std::vector<std::string>{"alpha", "Supercalifra", "gilistic", "beta"}));

    // And the standalone text box: one character wide at min-content.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "aa Supercalifragilistic bb");
    auto style = Hummingbird::Css::default_computed_style();
    style.word_wrap = Hummingbird::Css::ComputedStyle::WordWrap::Anywhere;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));
    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    DrawCaptureContext context;
    text_box->layout(context, {{0, 0, 1, 400}, Hummingbird::Layout::SizeConstraint::MinContent});
    EXPECT_FLOAT_EQ(text_box->get_rect().width, 8.0f) << "min-content is one character";
}

// A text box laid out on its own (not through a block's inline loop) follows
// the same rule: it used to break a long word only when the word opened the
// text, and to report one character as its narrowest.
TEST(BreakWordTest, AStandaloneTextBoxBreaksOnlyTheWordThatFitsNoLine) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto dom_text = Hummingbird::DOM::DomFactory::create_text(arena, "aa Supercalifragilistic bb");
    auto style = Hummingbird::Css::default_computed_style();
    style.word_wrap = Hummingbird::Css::ComputedStyle::WordWrap::BreakWord;
    dom_text->set_computed_style(std::make_shared<Hummingbird::Css::ComputedStyle>(style));

    auto text_box = Hummingbird::Layout::TextBox::create(dom_text.get());
    DrawCaptureContext context;
    text_box->layout(context, {{0, 0, 100, 400}});
    text_box->paint_self(context, {0.0f, 0.0f});
    ASSERT_EQ(context.draws.size(), 3u);
    // This path keeps the space a line ends with (it paints nothing).
    EXPECT_EQ(context.draws[0].text, "aa ");
    EXPECT_EQ(context.draws[1].text, "Supercalifra");
    EXPECT_EQ(context.draws[2].text, "gilistic bb");

    text_box->layout(context, {{0, 0, 1, 400}, Hummingbird::Layout::SizeConstraint::MinContent});
    EXPECT_FLOAT_EQ(text_box->get_rect().width, 160.0f) << "min-content is the longest word";
}
