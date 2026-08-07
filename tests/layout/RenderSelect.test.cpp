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

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "html/HtmlParser.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "layout/controls/RenderSelect.h"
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
