// `<select>` as a control rather than a stack of its options
// (T-FORM-SELECT-CONTROL-1).
//
// The engine had no `<select>` or `<option>` handling of any kind, so a
// drop-down was a plain block and each option a plain block with text.
// DuckDuckGo's region picker laid out at `rect=(65,124 200x2252.8)` — a 2250px
// wall of country names with the search results pushed off the bottom of it.
//
// The markup below is DuckDuckGo's own, trimmed: the whole point of the bug was
// that a real page produced it, and a two-option fixture would have been within
// an order of magnitude of correct even while broken.

#include "layout/controls/RenderSelect.h"

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "html/HtmlParser.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using Hummingbird::Css::Parser;
using Hummingbird::Css::StyleEngine;
using Hummingbird::DOM::Element;

namespace {

struct SelectFixture {
    Hummingbird::Core::ArenaAllocator arena{65536, 16};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<RenderObject> root;

    void build(const std::string& body_html, const std::string& css = "") {
        const std::string html = "<html><body>" + body_html + "</body></html>";
        Hummingbird::Html::Parser parser(arena, html);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);

        Parser css_parser("html, body, div { margin: 0; padding: 0; } " + css);
        auto sheet = css_parser.parse();
        StyleEngine engine;
        engine.apply(sheet, dom.get());

        TreeBuilder builder;
        root = builder.build(dom.get());
        root->layout(context, Rect{0, 0, 800, 600});
    }

    RenderObject* find_tag(const std::string& tag) const {
        RenderObject* found = nullptr;
        std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
            if (!node || found) return;
            if (const auto* el = dynamic_cast<const Element*>(node->get_dom_node())) {
                if (el->get_tag_name() == tag) {
                    found = node;
                    return;
                }
            }
            for (const auto& child : node->get_children()) visit(child.get());
        };
        visit(root.get());
        return found;
    }

    int count_boxes() const {
        int total = 0;
        std::function<void(const RenderObject*)> visit = [&](const RenderObject* node) {
            if (!node) return;
            ++total;
            for (const auto& child : node->get_children()) visit(child.get());
        };
        visit(root.get());
        return total;
    }
};

// DuckDuckGo's region picker, trimmed to a representative dozen. The long labels
// matter: the control sizes itself to the widest one.
const char* kDdgRegionPicker =
    "<div class='frm__select'><select name='kl'>"
    "<option value=''>All Regions</option>"
    "<option value='ar-es'>Argentina</option>"
    "<option value='au-en'>Australia</option>"
    "<option value='at-de'>Austria</option>"
    "<option value='be-fr'>Belgium (fr)</option>"
    "<option value='br-pt'>Brazil</option>"
    "<option value='cz-cs'>Czech Republic</option>"
    "<option value='de-de'>Germany</option>"
    "<option value='hk-tzh'>Hong Kong</option>"
    "<option value='us-en'>US (English)</option>"
    "<option value='uk-en'>United Kingdom</option>"
    "<option value='vn-en'>Vietnam (en)</option>"
    "</select></div>";

}  // namespace

// The bug, reduced to one number.
TEST(RenderSelectTest, ADropDownIsControlHeightNotOptionListHeight) {
    SelectFixture fixture;
    fixture.build(kDdgRegionPicker);

    auto* select = fixture.find_tag("select");
    ASSERT_NE(select, nullptr);
    EXPECT_LT(select->get_rect().height, 60.0f)
        << "the select is as tall as its option list: " << select->get_rect().height;
    EXPECT_GT(select->get_rect().height, 0.0f);
}

// The options must produce no boxes at all — not merely small ones. A drop-down's
// list is not part of the document's box tree.
TEST(RenderSelectTest, OptionsProduceNoBoxes) {
    SelectFixture fixture;
    fixture.build(kDdgRegionPicker);

    EXPECT_EQ(fixture.find_tag("option"), nullptr) << "an <option> was laid out into the document";

    // And the box count does not grow with the option count.
    SelectFixture one_option;
    one_option.build("<select><option>All Regions</option></select>");
    EXPECT_EQ(fixture.count_boxes() - 1, one_option.count_boxes())
        << "twelve options cost eleven more boxes than one; they should cost none "
           "(the difference of one is the DuckDuckGo wrapper div)";
}

// It still has to SAY something: an untouched select shows its first option,
// which is how DuckDuckGo's picker reads "All Regions".
TEST(RenderSelectTest, AnUntouchedSelectShowsItsFirstOption) {
    SelectFixture fixture;
    fixture.build(kDdgRegionPicker);

    auto* select = dynamic_cast<RenderSelect*>(fixture.find_tag("select"));
    ASSERT_NE(select, nullptr);
    EXPECT_EQ(select->selected_label(), "All Regions");
}

// ...and the `selected` option wins when one says so. DuckDuckGo's time filter
// marks `<option value="" selected="">Any Time</option>`.
TEST(RenderSelectTest, TheSelectedOptionIsTheOneShown) {
    SelectFixture fixture;
    fixture.build(
        "<select name='df'>"
        "<option value=''>Any Time</option>"
        "<option value='d'>Past Day</option>"
        "<option value='w' selected=''>Past Week</option>"
        "<option value='y'>Past Year</option>"
        "</select>");

    auto* select = dynamic_cast<RenderSelect*>(fixture.find_tag("select"));
    ASSERT_NE(select, nullptr);
    EXPECT_EQ(select->selected_label(), "Past Week");
}

// An empty `label` attribute does NOT blank the option: HTML §4.10.10 takes the
// attribute only "if there is one and its value is not the empty string". A
// review pass briefly removed that condition on the reading that `label=""` is
// a deliberate override; it is not, and the result was an option that rendered
// blank where every browser shows its text.
TEST(RenderSelectTest, AnEmptyLabelAttributeFallsBackToOptionText) {
    SelectFixture fixture;
    fixture.build(
        "<select>"
        "<option>First</option>"
        "<option selected label=''>This text must still be shown</option>"
        "</select>");

    auto* select = dynamic_cast<RenderSelect*>(fixture.find_tag("select"));
    ASSERT_NE(select, nullptr);
    EXPECT_EQ(select->selected_label(), "This text must still be shown");
}

// The non-empty case is the one the attribute exists for, and it still wins.
TEST(RenderSelectTest, ANonEmptyLabelAttributeOverridesOptionText) {
    SelectFixture fixture;
    fixture.build(
        "<select>"
        "<option>First</option>"
        "<option selected label='Shown'>Not shown</option>"
        "</select>");

    auto* select = dynamic_cast<RenderSelect*>(fixture.find_tag("select"));
    ASSERT_NE(select, nullptr);
    EXPECT_EQ(select->selected_label(), "Shown");
}

// Sized to the WIDEST option, not the selected one — a control that resized
// whenever the user picked something would be worse than one slightly too wide.
TEST(RenderSelectTest, ItSizesToItsWidestOptionNotItsSelectedOne) {
    SelectFixture narrow;
    narrow.build("<select><option>Fr</option></select>");
    SelectFixture wide;
    wide.build("<select><option>Fr</option><option>A considerably longer option label</option></select>");

    auto* narrow_box = narrow.find_tag("select");
    auto* wide_box = wide.find_tag("select");
    ASSERT_NE(narrow_box, nullptr);
    ASSERT_NE(wide_box, nullptr);
    EXPECT_GT(wide_box->get_rect().width, narrow_box->get_rect().width)
        << "the control ignored an option wider than the selected one";
    // Both are still control-height.
    EXPECT_FLOAT_EQ(wide_box->get_rect().height, narrow_box->get_rect().height);
}

// An author width wins, because DuckDuckGo sets one (`width: 140%`) and a
// control that ignored it would be back to laying out wrongly, just differently.
TEST(RenderSelectTest, AnAuthorWidthOverridesTheIntrinsicSize) {
    SelectFixture fixture;
    fixture.build(kDdgRegionPicker, "select { width: 200px; }");

    auto* select = fixture.find_tag("select");
    ASSERT_NE(select, nullptr);
    // 200px content box plus the user-agent padding and border.
    EXPECT_GT(select->get_rect().width, 200.0f);
    EXPECT_LT(select->get_rect().width, 240.0f);
}

// `<optgroup>` nests options one level deeper. Common enough on real forms that
// silently losing them would be a second version of this same bug.
TEST(RenderSelectTest, OptionsInsideAnOptGroupAreStillFound) {
    SelectFixture fixture;
    fixture.build(
        "<select>"
        "<optgroup label='Europe'><option>Germany</option><option selected=''>Poland</option></optgroup>"
        "<optgroup label='Asia'><option>Japan</option></optgroup>"
        "</select>");

    auto* select = dynamic_cast<RenderSelect*>(fixture.find_tag("select"));
    ASSERT_NE(select, nullptr);
    EXPECT_EQ(select->selected_label(), "Poland");
    EXPECT_EQ(fixture.find_tag("optgroup"), nullptr) << "an <optgroup> was laid out into the document";
}

// --- what actually gets drawn -------------------------------------------------

namespace {
// Records the label draw so the test can ask where it landed, rather than
// asserting on a box and hoping the text followed it.
struct SelectRecorder final : Hummingbird::Test::TestGraphicsContext {
    void draw_text(const std::string& text, float x, float y, const Hummingbird::TextStyle& style) override {
        texts.push_back({text, x, y});
        Hummingbird::Test::TestGraphicsContext::draw_text(text, x, y, style);
    }
    struct Drawn {
        std::string text;
        float x = 0.0f;
        float y = 0.0f;
    };
    std::vector<Drawn> texts;
};
}  // namespace

// DuckDuckGo restyles its selects: `display: block`, a percentage width, its own
// padding, and no border or background of its own. The label still has to be
// drawn, and drawn INSIDE the box — reported 2026-08-07 as the controls looking
// "kind of invisible" once they stopped being 2250px tall.
TEST(RenderSelectTest, TheLabelIsDrawnInsideTheBoxUnderAuthorStyling) {
    Hummingbird::Core::ArenaAllocator arena{32768, 16};
    SelectRecorder context;

    Hummingbird::Html::Parser parser(arena,
                                     "<html><body><div class='frm__select'><select name='kl'>"
                                     "<option value=''>All Regions</option>"
                                     "<option value='de-de'>Germany</option>"
                                     "</select></div></body></html>");
    auto parsed = parser.parse();
    auto dom = std::move(parsed.dom);

    // DuckDuckGo's own declarations for this control.
    Parser css_parser(
        "html, body, div { margin: 0; padding: 0; } "
        ".frm__select { width: 174px; } "
        "select { display: block; width: 140%; padding: 0 28px 0 12px; border: 0; }");
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom.get());

    TreeBuilder builder;
    auto root = builder.build(dom.get());
    root->layout(context, Rect{0, 0, 800, 600});

    RenderObject* select = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node || select) return;
        if (const auto* el = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (el->get_tag_name() == "select") {
                select = node;
                return;
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(root.get());
    ASSERT_NE(select, nullptr);

    select->paint_self(context, Point{0.0f, 0.0f});

    ASSERT_FALSE(context.texts.empty()) << "the control drew no label at all";
    const auto& drawn = context.texts.front();
    EXPECT_EQ(drawn.text, "All Regions");

    const Rect box = select->get_rect();
    EXPECT_GE(drawn.x, box.x) << "the label starts left of its own box";
    EXPECT_LE(drawn.x, box.x + box.width) << "the label starts right of its own box";
    // The label must sit inside the box, not below it — text drawn past the
    // bottom edge is the shape of "the control looks empty".
    //
    // `>=`, not `>`: this fixture is DDG's own `select { ... border: 0 }`, and
    // with the border actually removed and `padding: 0 28px 0 12px` giving no
    // top padding, the text legitimately starts at the top of the content box.
    // It read `>` and passed until 2026-08-17 only because `border: 0` was
    // silently ignored (a bare `0` tokenizes as a Number, and the border
    // shorthand only accepted a Length), so the UA border supplied an inset the
    // author had asked to remove. See BorderZeroRemovesAnExistingBorder.
    EXPECT_GE(drawn.y, box.y) << "the label is drawn above its own box";
    EXPECT_LE(drawn.y, box.y + box.height)
        << "the label's baseline fell below the box: " << drawn.y << " vs bottom " << (box.y + box.height);
}

// --- the box has to hold the text a REAL font produces ------------------------
//
// `TestGraphicsContext` reports a line box of exactly `font_size` — shorter than
// almost any real font, which puts leading above and below. The control's height
// was `font_size * 1.3`, so under the synthetic metrics the box was comfortably
// taller than the text and every test agreed with the constant.
//
// On the actual font the label came out TALLER than its own 20.8px box: the
// glyphs overflowed at both ends and the control read as empty with a sliver of
// text showing (reported 2026-08-07, "the box for it seems to be too small").
// This fixture reports the metrics a real font reports, which is the only way a
// test can see it.
namespace {
struct TallFontContext final : Hummingbird::Test::TestGraphicsContext {
    Hummingbird::TextMetrics measure_text(const std::string& text, const Hummingbird::TextStyle& style) override {
        const float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
        Hummingbird::TextMetrics metrics;
        metrics.width = static_cast<float>(text.size()) * font_size * 0.5f;
        // A font with a generous line box. Deliberately taller than the real
        // measurement that prompted this (Roboto at 16px reports ~1.23em, which
        // is SHORTER than the old `font_size * 1.3` guess and so could not have
        // exposed it): the point is that the guess is a guess, and fonts with
        // large line gaps — many CJK and fallback faces — exceed 1.3em.
        metrics.ascent = font_size * 1.05f;
        metrics.descent = font_size * 0.28f;
        metrics.height = metrics.ascent + metrics.descent;
        return metrics;
    }
    void draw_text(const std::string& text, float x, float y, const Hummingbird::TextStyle& style) override {
        drawn_top = y;
        drawn_text = text;
        Hummingbird::Test::TestGraphicsContext::draw_text(text, x, y, style);
    }
    float drawn_top = 0.0f;
    std::string drawn_text;
};
}  // namespace

TEST(RenderSelectTest, TheControlIsTallEnoughForTheFontsActualLineBox) {
    Hummingbird::Core::ArenaAllocator arena{32768, 16};
    TallFontContext context;

    Hummingbird::Html::Parser parser(
        arena, "<html><body><select><option>All Regions</option><option>Germany</option></select></body></html>");
    auto parsed = parser.parse();
    auto dom = std::move(parsed.dom);

    // `border-width`, not `border: 0` — the shorthand leaves the user-agent
    // border in place, and those two pixels were enough to hide the very
    // difference this test exists to measure.
    Parser css_parser("html, body { margin: 0; padding: 0; } select { padding: 0; border-width: 0; }");
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, dom.get());

    TreeBuilder builder;
    auto root = builder.build(dom.get());
    root->layout(context, Rect{0, 0, 800, 600});

    RenderObject* select = nullptr;
    std::function<void(RenderObject*)> visit = [&](RenderObject* node) {
        if (!node || select) return;
        if (const auto* el = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (el->get_tag_name() == "select") {
                select = node;
                return;
            }
        }
        for (const auto& child : node->get_children()) visit(child.get());
    };
    visit(root.get());
    ASSERT_NE(select, nullptr);

    const auto metrics = context.measure_text("All Regions", Hummingbird::TextStyle{});
    const Rect box = select->get_rect();
    EXPECT_GE(box.height, metrics.height)
        << "the control is shorter than one line of its own text: " << box.height << " vs " << metrics.height;

    // ...and the glyphs actually land inside it, top and bottom.
    //
    // `draw_text`'s y is the TOP of the text, not the baseline: the platform
    // blits the glyph texture from that corner and `TextBox` passes a line top.
    // The first version of this test assumed a baseline, which made it agree
    // with code that drew the label an ascent too low — the exact bug it was
    // written to catch.
    select->paint_self(context, Point{0.0f, 0.0f});
    ASSERT_EQ(context.drawn_text, "All Regions");
    const float ink_top = context.drawn_top;
    const float ink_bottom = context.drawn_top + metrics.height;
    EXPECT_GE(ink_top, box.y) << "the label's top is cut off by the box";
    EXPECT_LE(ink_bottom, box.y + box.height) << "the label's bottom is cut off by the box";
}
