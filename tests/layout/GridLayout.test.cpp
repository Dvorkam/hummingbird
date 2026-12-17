#include <gtest/gtest.h>

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "html/HtmlParser.h"
#include "layout/TreeBuilder.h"
#include "layout/grid/GridBox.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Css;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Layout;

namespace {

RenderObject* find_by_id(RenderObject* node, std::string_view id) {
    if (!node) return nullptr;
    if (auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        if (const auto* attr = element->find_attribute("id")) {
            if (*attr == id) return node;
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_by_id(child.get(), id)) return found;
    }
    return nullptr;
}

struct GridFixture {
    Hummingbird::Core::ArenaAllocator arena{16384};
    Hummingbird::Core::ArenaPtr<Element> body;
    std::unique_ptr<RenderObject> render_root;
    Hummingbird::Test::TestGraphicsContext context;

    // <body>[<div id="host">]<div id="c"> <div class="gi" id="i0"/> ... </div></body>
    //
    // `shrink_to_fit_host` wraps the grid in a box that has to MEASURE it, which
    // is the only way an intrinsic width is asked for at all.
    void build(const std::string& css, int item_count, bool shrink_to_fit_host = false) {
        body = DomFactory::create_element(arena, "body");
        auto container = DomFactory::create_element(arena, "div");
        container->set_attribute("id", "c");
        for (int i = 0; i < item_count; ++i) {
            auto item = DomFactory::create_element(arena, "div");
            item->set_attribute("id", "i" + std::to_string(i));
            item->set_attribute("class", "gi");
            container->append_child(std::move(item));
        }
        if (shrink_to_fit_host) {
            auto host = DomFactory::create_element(arena, "div");
            host->set_attribute("id", "host");
            host->append_child(std::move(container));
            body->append_child(std::move(host));
        } else {
            body->append_child(std::move(container));
        }

        std::string full_css = "body, div { margin: 0; padding: 0; } .gi { height: 20px; } " + css;
        Parser parser(full_css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());

        TreeBuilder builder;
        render_root = builder.build(body.get());
        ASSERT_NE(render_root, nullptr);
        Rect viewport{0, 0, 800, 600};
        render_root->layout(context, viewport);
    }

    Rect rect(std::string_view id) {
        auto* node = find_by_id(render_root.get(), id);
        return node ? node->get_rect() : Rect{-1, -1, -1, -1};
    }
};

}  // namespace

TEST(GridLayoutTest, ThreeEqualFrColumns) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: repeat(3, 1fr); width: 300px; }", 3);
    EXPECT_FLOAT_EQ(fixture.rect("i0").x, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 100.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").x, 100.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i2").x, 200.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i2").width, 100.0f);
    // All three sit on the first row.
    EXPECT_FLOAT_EQ(fixture.rect("i0").y, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i2").y, 0.0f);
}

TEST(GridLayoutTest, FixedTrackPlusFrFillsRemainder) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: 100px 1fr; width: 300px; }", 2);
    EXPECT_FLOAT_EQ(fixture.rect("i0").x, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 100.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").x, 100.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").width, 200.0f);
}

TEST(GridLayoutTest, ColumnGapReducesTrackSpace) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: repeat(2, 1fr); gap: 20px; width: 220px; }", 2);
    // 220 - 20 gap = 200 free, split 100/100.
    EXPECT_FLOAT_EQ(fixture.rect("i0").x, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 100.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").x, 120.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").width, 100.0f);
}

TEST(GridLayoutTest, AutoPlacementWrapsToNextRow) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: repeat(3, 1fr); width: 300px; }", 4);
    // 4th item wraps to row 2 at column 0.
    EXPECT_FLOAT_EQ(fixture.rect("i3").x, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i3").y, 20.0f);  // below row 0 (height 20, no gap)
}

TEST(GridLayoutTest, RowGapOffsetsSecondRow) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: repeat(2, 1fr); row-gap: 10px; width: 200px; }", 3);
    // Row 0: i0,i1. Row 1: i2 at y = 20 (row height) + 10 (row gap).
    EXPECT_FLOAT_EQ(fixture.rect("i2").y, 30.0f);
}

TEST(GridLayoutTest, LineBasedSpanPlacement) {
    GridFixture fixture;
    fixture.build(
        "#c { display: grid; grid-template-columns: repeat(3, 1fr); width: 300px; } "
        "#i0 { grid-column: 1 / 3; }",
        2);
    // i0 spans columns 1-2 (200px); i1 auto-places into the free column 3.
    EXPECT_FLOAT_EQ(fixture.rect("i0").x, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 200.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").x, 200.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").width, 100.0f);
}

TEST(GridLayoutTest, SpanKeywordPlacement) {
    GridFixture fixture;
    fixture.build(
        "#c { display: grid; grid-template-columns: repeat(3, 1fr); width: 300px; } "
        "#i0 { grid-column: span 2; }",
        2);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 200.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").x, 200.0f);
}

TEST(GridLayoutTest, ItemsStretchToCellByDefault) {
    GridFixture fixture;
    // No explicit item width -> stretch across the column.
    fixture.build("#c { display: grid; grid-template-columns: 1fr; width: 250px; }", 1);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 250.0f);
}

// ...but a stretch still respects the item's own max-width (CSS Box Alignment 3
// §6.1). The item laid itself out at 100px and the stretch then pulled its box
// out to the whole 300px track around that 100px of content.
TEST(GridLayoutTest, AStretchedItemStillStopsAtItsMaxWidth) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: 300px; } #i0 { max-width: 100px; padding: 0 10px; }", 1);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 120.0f) << "max-width is content-box here, so the border box is 120px";
}

// T-LAYOUT-GRID-INTRINSIC-WIDTH-1 (the half that is correct today).
//
// A shrink-to-fit grid with fixed tracks measures as the sum of those tracks.
// Closing the flex justification balloon nearly took this with it: the guard
// that stops trusting a child's laid-out x was first written to cover grid too,
// on the argument that a track placement is a placement rather than a running
// sum. The argument is right and the change was still wrong — the fallback is a
// block's "widest child" rule, and a grid's intrinsic width is neither a max nor
// a sum of CHILDREN. It measured this case as 200px instead of 300px.
//
// Pinned here because the regression passed every existing test.
//
// What this asserts is CURRENT behaviour, and current behaviour reaches 300 by
// a route that only works for fixed tracks: the items are inline-level, so
// their laid-out x is trusted, and with fixed tracks that x is a real offset
// rather than a fraction of the probe. Make the tracks `1fr 1fr` and the same
// route reports 100000. So this is a regression guard, not a statement that
// grid intrinsic sizing is right — that is T-LAYOUT-GRID-INTRINSIC-WIDTH-1, and
// the balloon belongs to the ticket rather than to this fixture.
TEST(GridLayoutTest, AShrinkToFitGridMeasuresTheSumOfItsFixedTracks) {
    GridFixture fixture;
    fixture.build(
        "#host { display: inline-block; } "
        "#c { display: grid; grid-template-columns: 100px 200px; } "
        "#i0, #i1 { display: inline-block; height: 10px; }",
        2, /*shrink_to_fit_host=*/true);

    EXPECT_FLOAT_EQ(fixture.rect("c").width, 300.0f)
        << "a 100px + 200px grid measured " << fixture.rect("c").width
        << "px; 200 is the widest track, which is a block's rule and not a grid's";
}

// --- T-CSS-GRID-REPEAT-AUTO-FILL-1, layout half -----------------------------
//
// `repeat(auto-fill | auto-fit, ...)`: the number of repetitions is layout's to
// count (CSS Grid 1 §7.2.3.2). Until this, style dropped the whole list and
// the grid was one column.

namespace {

// seznam.cz's services panel ("Služby"), as served on 2026-12-10: the grid
// container and its first badges verbatim (seven of twenty-four), the rules
// from homepage.min.css verbatim. `html{font-size:100%}`, so 1rem is 16px:
// 70px columns, an 8px column gap, a 4px row gap, 8px of padding either side.
constexpr std::string_view kSeznamServicesCss =
    ".ogm-services-dashboard__content{display:grid;padding-bottom:.25rem;overflow:hidden;-ms-flex-pack:space-evenly;"
    "justify-content:space-evenly;gap:.25rem .5rem;grid-template-columns:repeat(auto-fill,4.375rem)}"
    ".atm-service-dashboard-badge{margin:.125rem 0;padding:.375rem 0 .125rem;min-width:3.75rem;height:4.375rem;"
    "gap:.25rem;color:var(--neutral-3)}"
    ".atm-service-dashboard-badge__title{margin-bottom:.5rem}"
    ".pl-2{padding-left:.5rem}.pr-2{padding-right:.5rem}.w-8{width:2rem}.h-8{height:2rem}.h-full{height:100%}"
    ".d-block{display:block}.d-flex{display:-ms-flexbox;display:flex}"
    ".flex-column{-ms-flex-direction:column;flex-direction:column}"
    ".align-items-center{-ms-flex-align:center;align-items:center}"
    ".align-items-end{-ms-flex-align:end;align-items:flex-end}"
    ".font-12{font-size:.75rem}.line-height-14{line-height:.875rem}.text-center{text-align:center}"
    ".atm-link{text-decoration:none}";

std::string seznam_badge(std::string_view site, std::string_view icon, std::string_view title) {
    std::string badge = "<div><a href=\"https://";
    badge += site;
    badge +=
        "/?utm_medium=ribbon-sluzeb&amp;utm_source=www.seznam.cz\" target=\"_blank\" class=\"atm-link "
        "atm-link--styled color-primary-1 d-flex flex-column focusable-box align-items-center cursor-pointer "
        "atm-service-dashboard-badge\" rel=\"noopener\"><div class=\"w-8 h-8\"><picture class=\"d-block "
        "atm-picture\"><img class=\"d-block atm-picture__img atm-picture__img--loaded\" src=\"https://d32-a.sdn.cz/"
        "d_32/c_static_qI_A/oO2vAwAnTpCpx1yETIIlcakR/6179/media/img/services/";
    badge += icon;
    badge +=
        ".svg\" alt=\"\"/></picture></div><span class=\"h-full d-flex align-items-end font-12 line-height-14 "
        "text-center atm-service-dashboard-badge__title\">";
    badge += title;
    badge += "</span></a></div>";
    return badge;
}

struct SeznamServicesPanel {
    Hummingbird::Core::ArenaAllocator arena{1 << 16};
    std::string html;  // the parser reads it in place
    Hummingbird::Html::Parser::Result parsed;
    std::unique_ptr<RenderObject> root;
    Hummingbird::Test::TestGraphicsContext context;
    std::vector<Rect> badges;  // the grid's items, in document order

    explicit SeznamServicesPanel(float column_width)
        : html(markup(column_width)), parsed(Hummingbird::Html::Parser(arena, html).parse()) {
        Parser parser(std::string("body, div { margin: 0; padding: 0; } ") + std::string(kSeznamServicesCss));
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
        root = TreeBuilder().build(parsed.dom.get());
        root->layout(context, Rect{0, 0, 1280, 800});
        if (auto* grid = find_by_id(root.get(), "grid")) {
            for (const auto& child : grid->get_children()) {
                badges.push_back(child->get_rect());
            }
        }
    }

    static std::string markup(float column_width) {
        // The one addition to the served markup: an id on the grid, to find it.
        std::string text = "<div style=\"width:" + std::to_string(column_width) +
                           "px\"><div id=\"grid\" class=\"pr-2 pl-2 ogm-services-dashboard__content\">";
        text += seznam_badge("mapy.com", "mapy", "Mapy");
        text += seznam_badge("www.sbazar.cz", "bazar", "Bazar");
        text += seznam_badge("www.sreality.cz", "reality", "Reality");
        text += seznam_badge("www.sauto.cz", "auto", "Auto");
        text += seznam_badge("www.zbozi.cz", "zbozi", "Zbo\xC5\xBE\xC3\xAD");
        text += seznam_badge("www.firmy.cz", "firmy", "Firmy");
        text += seznam_badge("www.stream.cz", "stream", "Stream");
        return text + "</div></div>";
    }
};

}  // namespace

// The ticket's acceptance: a six-column icon grid. 500px of column leaves 484px
// of content; six 70px tracks and five 8px gaps are 460px, a seventh would need
// 538px. The seventh badge starts the second row.
TEST(GridAutoRepeatTest, TheSeznamServicesPanelIsSixBadgesAcross) {
    SeznamServicesPanel panel(500.0f);
    ASSERT_EQ(panel.badges.size(), 7u);
    for (size_t i = 0; i < 6; ++i) {
        EXPECT_FLOAT_EQ(panel.badges[i].width, 70.0f) << "badge " << i;
        EXPECT_FLOAT_EQ(panel.badges[i].y, panel.badges[0].y) << "badge " << i << " is on the first row";
        if (i > 0) {
            // `>=`: the rule also says `justify-content: space-evenly`, which may
            // spread the columns further apart but never closer than the gap.
            EXPECT_GE(panel.badges[i].x - panel.badges[i - 1].x, 78.0f - 0.01f) << "badge " << i;
        }
    }
    EXPECT_GE(panel.badges[0].x, 8.0f - 0.01f) << "inside the left padding";
    EXPECT_LE(panel.badges[5].x + panel.badges[5].width, 492.0f + 0.01f) << "inside the right padding";
    EXPECT_GT(panel.badges[6].y, panel.badges[0].y) << "the seventh wraps";
    EXPECT_FLOAT_EQ(panel.badges[6].x, panel.badges[0].x);
}

// The same panel in a 316px column (300px of content): three across.
TEST(GridAutoRepeatTest, TheSeznamServicesPanelIsThreeAcrossInANarrowColumn) {
    SeznamServicesPanel panel(316.0f);
    ASSERT_EQ(panel.badges.size(), 7u);
    EXPECT_FLOAT_EQ(panel.badges[1].y, panel.badges[0].y);
    EXPECT_FLOAT_EQ(panel.badges[2].y, panel.badges[0].y);
    EXPECT_GT(panel.badges[3].y, panel.badges[0].y) << "the fourth wraps";
    EXPECT_FLOAT_EQ(panel.badges[3].x, panel.badges[0].x);
    EXPECT_GT(panel.badges[6].y, panel.badges[3].y) << "and the seventh starts a third row";
    EXPECT_FLOAT_EQ(panel.badges[2].width, 70.0f);
}

// The count: the most repetitions whose tracks AND gaps fit, and never none.
TEST(GridAutoRepeatTest, CountsTheRepetitionsThatFitGapsIncluded) {
    {
        // 3 x 100 + 2 x 10 = 320: an exact fit is a fit.
        GridFixture fixture;
        fixture.build("#c { display: grid; grid-template-columns: repeat(auto-fill, 100px); gap: 10px; width: 320px; }",
                      4);
        EXPECT_FLOAT_EQ(fixture.rect("i2").x, 220.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").y, 0.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i3").x, 0.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i3").y, 30.0f) << "20px row + 10px gap";
    }
    {
        // One pixel less and the third column no longer fits.
        GridFixture fixture;
        fixture.build("#c { display: grid; grid-template-columns: repeat(auto-fill, 100px); gap: 10px; width: 319px; }",
                      4);
        EXPECT_FLOAT_EQ(fixture.rect("i1").x, 110.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").x, 0.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").y, 30.0f);
    }
    {
        // Narrower than one track: still one column, and it overflows.
        GridFixture fixture;
        fixture.build("#c { display: grid; grid-template-columns: repeat(auto-fill, 100px); width: 50px; }", 2);
        EXPECT_FLOAT_EQ(fixture.rect("i0").width, 100.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").x, 0.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").y, 20.0f);
    }
}

// Explicit tracks beside the group take their room first, and the repetitions
// go where the group was written. 400 - 50 leaves room for three 100px tracks;
// the trailing 1fr (counted as zero) gets the 50px that remain.
TEST(GridAutoRepeatTest, ExplicitTracksBesideTheGroupKeepTheirPlaces) {
    GridFixture fixture;
    fixture.build("#c { display: grid; grid-template-columns: 50px repeat(auto-fill, 100px) 1fr; width: 400px; }", 6);
    EXPECT_FLOAT_EQ(fixture.rect("i0").width, 50.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i1").x, 50.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i3").x, 250.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i3").width, 100.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i4").x, 350.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i4").width, 50.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i5").x, 0.0f);
    EXPECT_FLOAT_EQ(fixture.rect("i5").y, 20.0f);
}

// `minmax(100px, 1fr)` is COUNTED in 100px steps and SIZED as 1fr: 350px holds
// three, and they share it. `auto-fill` keeps the tracks no item sits in;
// `auto-fit` collapses them, gaps and all, so two items share the whole row.
TEST(GridAutoRepeatTest, AutoFillKeepsEmptyTracksAndAutoFitCollapsesThem) {
    {
        GridFixture fixture;
        fixture.build(
            "#c { display: grid; grid-template-columns: repeat(auto-fill, minmax(100px, 1fr)); width: 350px; }", 2);
        EXPECT_NEAR(fixture.rect("i0").width, 350.0f / 3.0f, 0.01f);
        EXPECT_NEAR(fixture.rect("i1").x, 350.0f / 3.0f, 0.01f);
    }
    {
        GridFixture fixture;
        fixture.build(
            "#c { display: grid; grid-template-columns: repeat(auto-fit, minmax(100px, 1fr)); gap: 10px; "
            "width: 350px; }",
            2);
        // Three fit (320px); one is empty and goes, with its gap: (350 - 10) / 2.
        EXPECT_FLOAT_EQ(fixture.rect("i0").width, 170.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").x, 180.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").width, 170.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").y, 0.0f);
    }
    {
        // Enough items to fill every repetition: the two keywords agree.
        GridFixture fixture;
        fixture.build(
            "#c { display: grid; grid-template-columns: repeat(auto-fit, minmax(100px, 1fr)); width: 350px; }", 4);
        EXPECT_NEAR(fixture.rect("i2").x, 700.0f / 3.0f, 0.01f);
        EXPECT_FLOAT_EQ(fixture.rect("i3").y, 20.0f);
    }
}

// With no definite inline size there is nothing to count against: one
// repetition, unless the author gave a max-width (the most that fit it) or a
// min-width (the fewest that reach it). The host is shrink-to-fit, so the grid
// is measured before it is laid out.
TEST(GridAutoRepeatTest, AnIndefiniteWidthCountsAgainstMaxOrMinWidthElseOnce) {
    const std::string base =
        "#host { display: inline-block; } #i0, #i1, #i2, #i3 { display: inline-block; height: 10px; } "
        "#c { display: grid; grid-template-columns: repeat(auto-fill, 100px); ";
    {
        GridFixture fixture;
        fixture.build(base + "}", 4, /*shrink_to_fit_host=*/true);
        EXPECT_FLOAT_EQ(fixture.rect("c").width, 100.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").x, 0.0f) << "one column";
    }
    {
        GridFixture fixture;
        fixture.build(base + "max-width: 250px; }", 4, /*shrink_to_fit_host=*/true);
        EXPECT_FLOAT_EQ(fixture.rect("c").width, 200.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i1").x, 100.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").x, 0.0f) << "two columns fit 250px";
    }
    {
        GridFixture fixture;
        fixture.build(base + "min-width: 250px; }", 4, /*shrink_to_fit_host=*/true);
        EXPECT_FLOAT_EQ(fixture.rect("c").width, 300.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").x, 200.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i3").x, 0.0f) << "three columns are the fewest that reach 250px";
    }
}

// Rows count against a definite height the same way; without one, once.
TEST(GridAutoRepeatTest, RowsRepeatToFillADefiniteHeight) {
    {
        GridFixture fixture;
        fixture.build("#c { display: grid; grid-template-rows: repeat(auto-fill, 30px); height: 100px; }", 4);
        EXPECT_FLOAT_EQ(fixture.rect("i1").y, 30.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").y, 60.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i3").y, 90.0f) << "three 30px rows fit 100px; the fourth row is implicit";
    }
    {
        GridFixture fixture;
        fixture.build("#c { display: grid; grid-template-rows: repeat(auto-fill, 30px); }", 3);
        EXPECT_FLOAT_EQ(fixture.rect("i1").y, 30.0f);
        EXPECT_FLOAT_EQ(fixture.rect("i2").y, 50.0f) << "one 30px row, then implicit 20px rows";
    }
}

// --- The size of a grid is not the page's to choose (T-LAYOUT-GRID-AUTO-FIT-FREEZE-1) ---
//
// Fresh-eyes review 2026-12-10, finding 4. The ceiling on an auto-repeat was
// 1000 REPETITIONS, so a group of G tracks made 1000 * G columns, and the
// `auto-fit` collapse erased the empty ones one at a time from the front of
// the vector. The reviewer's 9 KB rule (a group of a thousand 0.001px tracks in
// a 1000px container) made a million columns and one layout took 231 s; with a
// hundred tracks in the group, 478 ms.
//
// The tests below COUNT (`GridBox::track_step_count`: tracks written out,
// columns visited by the collapse, rows visited by placement) or read geometry
// that only the limit produces. None of them is timed.

namespace {

// A page from markup, with the grid counter reset before layout.
struct CountedGridPage {
    Hummingbird::Core::ArenaAllocator arena{1 << 20};
    Hummingbird::Html::Parser::Result parsed;
    std::unique_ptr<RenderObject> root;
    Hummingbird::Test::TestGraphicsContext context;
    uint64_t steps = 0;

    CountedGridPage(const std::string& html, const std::string& css)
        : parsed(Hummingbird::Html::Parser(arena, html).parse()) {
        Parser parser("body, div { margin: 0; padding: 0; } " + css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
        root = TreeBuilder().build(parsed.dom.get());
        if (!root) return;
        GridBox::reset_track_step_count();
        root->layout(context, Rect{0, 0, 1280, 800});
        steps = GridBox::track_step_count();
    }

    Rect rect(std::string_view id) {
        auto* node = root ? find_by_id(root.get(), id) : nullptr;
        return node ? node->get_rect() : Rect{-1, -1, -1, -1};
    }
};

std::string repeated(std::string_view piece, int count) {
    std::string text;
    for (int i = 0; i < count; ++i) {
        text += piece;
    }
    return text;
}

constexpr uint64_t kLimit = static_cast<uint64_t>(GridBox::kMaxTracks);

}  // namespace

// The reviewer's input, verbatim but for the ids: the rule, and two children.
// A thousand tracks of 0.001px are one pixel a repetition, so 1000px asks for
// a thousand repetitions -- a million columns.
TEST(GridTrackLimitTest, TheReviewersAutoFitRuleStaysUnderTheTrackLimit) {
    CountedGridPage page("<div class=g><div id=a>a</div><div id=b>b</div></div>",
                         ".g{display:grid;width:1000px;grid-template-columns:repeat(auto-fit," +
                             repeated(" 0.001px", 1000) + ")}");
    ASSERT_NE(page.root, nullptr);
    ASSERT_GT(page.steps, 0u) << "the counter is not wired to grid layout";
    // The tracks written out, each visited once by the collapse, and a
    // handful of rows for two items.
    EXPECT_LE(page.steps, 3 * kLimit) << page.steps << " track steps for one layout";
    // What the page shows is what it showed after 231 s: the two items in the
    // two columns that are left.
    EXPECT_NEAR(page.rect("a").x, 0.0f, 0.0001f);
    EXPECT_NEAR(page.rect("b").x, 0.001f, 0.0001f);
    EXPECT_FLOAT_EQ(page.rect("b").y, page.rect("a").y);
    std::cout << "[grid-cost] reviewer's auto-fit rule: " << page.steps << " track steps\n";
}

// The limit seen from the page, with `auto-fill` so the columns stay: one
// item more than the limit, auto-placed. The first row holds as many items as
// there are columns, and the one after them starts the second row. With a
// million columns they were all on the first.
TEST(GridTrackLimitTest, AnAutoRepeatedGroupStopsAtTheTrackLimit) {
    GridFixture fixture;
    fixture.build("#c { display: grid; width: 1000px; grid-template-columns: repeat(auto-fill," +
                      repeated(" 0.001px", 1000) + "); }",
                  GridBox::kMaxTracks + 1);
    const std::string last_in_row = "i" + std::to_string(GridBox::kMaxTracks - 1);
    const std::string wrapped = "i" + std::to_string(GridBox::kMaxTracks);
    EXPECT_FLOAT_EQ(fixture.rect(last_in_row).y, 0.0f);
    EXPECT_NEAR(fixture.rect(last_in_row).x, static_cast<float>(GridBox::kMaxTracks - 1) * 0.001f, 0.01f);
    EXPECT_FLOAT_EQ(fixture.rect(wrapped).y, 20.0f) << "the item after the last column starts the second row";
    EXPECT_FLOAT_EQ(fixture.rect(wrapped).x, 0.0f);
}

// A row line or a row span past the limit is moved inside it (CSS Grid 1 5.4:
// the area "must be clamped to within this limited grid"). With a 1px row gap
// the item's row shows in its y: row N starts after N - 1 gaps.
// `grid-row: 3000000` used to make three million rows -- and 2 000 000 000,
// which is as easy to write, two thousand million.
TEST(GridTrackLimitTest, ARowLineOrSpanPastTheLimitIsMovedInside) {
    const float last_row_y = static_cast<float>(GridBox::kMaxTracks - 1);
    {
        GridFixture fixture;
        fixture.build("#c { display: grid; row-gap: 1px; } #i0 { grid-row: 3000000; }", 1);
        EXPECT_FLOAT_EQ(fixture.rect("i0").y, last_row_y);
        EXPECT_FLOAT_EQ(fixture.rect("c").height, last_row_y + 20.0f);
    }
    {
        GridFixture fixture;
        fixture.build("#c { display: grid; row-gap: 1px; } #i0 { grid-row: span 2000000000; }", 1);
        EXPECT_FLOAT_EQ(fixture.rect("i0").y, 0.0f);
        EXPECT_FLOAT_EQ(fixture.rect("c").height, last_row_y) << "the gaps of the rows it spans hold the 20px item";
    }
    {
        // A line and a span that together pass the limit: the span is kept
        // and the area ends on the last row.
        GridFixture fixture;
        fixture.build("#c { display: grid; row-gap: 1px; } #i0 { grid-row: " +
                          std::to_string(GridBox::kMaxTracks - 1) + " / span 5; }",
                      1);
        EXPECT_FLOAT_EQ(fixture.rect("i0").y, static_cast<float>(GridBox::kMaxTracks - 5));
    }
}

// The collapse visits each column once. Four times the columns must cost
// about four times the steps; erasing from the front cost sixteen.
TEST(GridCostTest, CollapsingEmptyAutoFitColumnsIsLinearInTheColumns) {
    const auto steps_at = [](int width) {
        CountedGridPage page("<div class=g><div>a</div><div>b</div></div>",
                             ".g{display:grid;width:" + std::to_string(width) +
                                 "px;grid-template-columns:repeat(auto-fit,1px)}");
        return page.steps;
    };
    const uint64_t narrow = steps_at(200);
    const uint64_t wide = steps_at(800);
    ASSERT_GT(narrow, 0u);
    EXPECT_LT(wide, narrow * 6) << "4x the columns cost " << (static_cast<double>(wide) / narrow) << "x the steps ("
                                << narrow << " at 200 columns, " << wide << " at 800)";
}

// Placement costs what is placed, not the area of the grid. Forty items each
// covering the largest grid there can be are forty ranges in each of its rows;
// as a matrix of flags they were forty times its area.
TEST(GridCostTest, ItemsCoveringTheLargestGridCostTheirRowsNotTheirArea) {
    const int items = 40;
    const std::string limit = std::to_string(GridBox::kMaxTracks);
    CountedGridPage page("<div class=g>" + repeated("<div class=all>x</div>", items) + "</div>",
                         ".g{display:grid;width:" + limit + "px;grid-template-columns:repeat(auto-fill,1px)}"
                         ".all{grid-column:1 / span " + limit + ";grid-row:1 / span " + limit + "}");
    ASSERT_NE(page.root, nullptr);
    ASSERT_GT(page.steps, 0u);
    EXPECT_LE(page.steps, (static_cast<uint64_t>(items) + 2) * kLimit)
        << page.steps << " track steps for " << items << " items";
    std::cout << "[grid-cost] 40 items covering the largest grid: " << page.steps << " track steps\n";
}

// Items sent to one column look for their row where the last one stopped
// looking. Eight times the items must cost about eight times the steps;
// walking the column from the top for each of them cost sixty-four.
TEST(GridCostTest, ItemsInOneExplicitColumnDoNotRescanTheColumn) {
    const auto steps_at = [](int items) {
        CountedGridPage page("<div class=g>" + repeated("<div class=two>x</div>", items) + "</div>",
                             ".g{display:grid;width:400px;grid-template-columns:100px 100px}"
                             ".two{grid-column:2}");
        return page.steps;
    };
    const uint64_t few = steps_at(200);
    const uint64_t many = steps_at(1600);
    ASSERT_GT(few, 0u);
    EXPECT_LT(many, few * 12) << "8x the items cost " << (static_cast<double>(many) / few) << "x the steps (" << few
                              << " at 200 items, " << many << " at 1600)";
}

// Albers's page from S069#2, at a size a test can carry: items in
// `grid-column: 1`, each with one of many different `grid-row: span k`. They
// stack without a hole, so finding each one's row is a matter of knowing where
// the column ends. The search remembered that per ROW SPAN only, so every span
// walked the column again: spans x rows, 13.7 s at ten thousand items and a
// thousand spans. What is taken in a column does not depend on who asks.
// The items are empty, so with a 1px row gap an item's row is its y.
TEST(GridCostTest, ManyDifferentRowSpansInOneColumnWalkTheColumnOnce) {
    const int spans = 50;
    const int items = 300;
    std::string css = ".g{display:grid;row-gap:1px}.g>div{grid-column:1}";
    for (int k = 1; k <= spans; ++k) {
        css += ".s" + std::to_string(k) + "{grid-row:span " + std::to_string(k) + "}";
    }
    std::string html = "<div class=g>";
    for (int i = 0; i < items; ++i) {
        html += "<div class=s" + std::to_string(i % spans + 1) + " id=i" + std::to_string(i) + "></div>";
    }
    CountedGridPage page(html + "</div>", css);
    ASSERT_NE(page.root, nullptr);
    ASSERT_GT(page.steps, 0u);
    // Six rounds of spans 1..50: 1275 rows a round, and the last item, fifty
    // rows high, ends the column.
    const uint64_t rows = static_cast<uint64_t>(items / spans) * (spans * (spans + 1) / 2);
    EXPECT_FLOAT_EQ(page.rect("i299").y, static_cast<float>(rows - spans));
    // Each row is marked once, looked at once by the item that takes it and
    // once by the walk to the first open row.
    EXPECT_LE(page.steps, 4 * rows) << page.steps << " track steps for " << rows << " rows";
    std::cout << "[grid-cost] 300 items, 50 row spans, " << rows << " rows: " << page.steps << " track steps\n";
}

// A search that fails on a taken row goes on from the row after it. One item
// on row 1000 and a second one a thousand rows high: every start above row
// 1000 runs into the same item, and trying them one by one looked at half a
// million rows to learn it a thousand times.
TEST(GridCostTest, ASearchForARowPassesATakenRowOnce) {
    CountedGridPage page("<div class=g><div id=low></div><div id=tall></div></div>",
                         ".g{display:grid;row-gap:1px}.g>div{grid-column:1}"
                         "#low{grid-row:1000}#tall{grid-row:span 1000}");
    ASSERT_NE(page.root, nullptr);
    EXPECT_FLOAT_EQ(page.rect("low").y, 999.0f);
    EXPECT_FLOAT_EQ(page.rect("tall").y, 1000.0f) << "the first thousand free rows in a row start below the item";
    EXPECT_LE(page.steps, 6 * kLimit) << page.steps << " track steps for two items";
}

// Rows made by placement count against `GridBox::kMaxRows` (CSS Grid 1 5.4:
// an area outside the limited grid "must be clamped to within" it). Items a
// thousand rows high in one column, two more than the limit has room for: the
// last one that fits ends on the last row there is, and the two after it are
// put where it is. Ten thousand such items, a 250 KB page, asked for ten
// million rows. With a 1px row gap an item's row is its y. The expectations
// follow the constant; tall items keep the page small whatever it is.
TEST(GridTrackLimitTest, RowsMadeByPlacementStopAtTheRowLimit) {
    const int span = GridBox::kMaxTracks;
    const int fitting = GridBox::kMaxRows / span;
    ASSERT_GE(fitting, 2);
    ASSERT_EQ(GridBox::kMaxRows % span, 0) << "the expectations assume whole items fill the limit";
    const float last_start = static_cast<float>(GridBox::kMaxRows - span);
    std::string html = "<div class=g id=g>";
    for (int i = 0; i < fitting + 2; ++i) {
        html += "<div id=i" + std::to_string(i) + ">x</div>";
    }
    CountedGridPage page(html + "</div>", ".g{display:grid;row-gap:1px}.g>div{grid-column:1;grid-row:span " +
                                              std::to_string(span) + "}");
    ASSERT_NE(page.root, nullptr);
    const auto y_of = [&](int index) { return page.rect("i" + std::to_string(index)).y; };
    EXPECT_FLOAT_EQ(y_of(1), static_cast<float>(span));
    EXPECT_FLOAT_EQ(y_of(fitting - 1), last_start);
    EXPECT_FLOAT_EQ(y_of(fitting), last_start) << "no room below: clamped to the last rows";
    EXPECT_FLOAT_EQ(y_of(fitting + 1), last_start);
    EXPECT_FLOAT_EQ(page.rect("g").height, static_cast<float>(GridBox::kMaxRows - 1)) << "one gap fewer than rows";
    // Each item's rows are looked at once, marked once, and passed once by
    // the walk to the first open row.
    EXPECT_LE(page.steps, 4 * static_cast<uint64_t>(fitting + 2) * kLimit)
        << page.steps << " track steps for " << (fitting + 2) << " items";
}

// The same limit where both the row and the column are auto: the placement
// cursor stops at the last area inside the limit. Two columns of items a
// thousand rows high fill it; the three after them go to column one of the
// last band, and an ordinary item after those to the last row.
TEST(GridTrackLimitTest, AutoPlacedItemsPastTheRowLimitGoToTheLastRows) {
    const int span = GridBox::kMaxTracks;
    const int fitting = 2 * (GridBox::kMaxRows / span);
    ASSERT_GE(fitting, 2);
    ASSERT_EQ(GridBox::kMaxRows % span, 0) << "the expectations assume whole items fill the limit";
    const float last_start = static_cast<float>(GridBox::kMaxRows - span);
    std::string html = "<div class=g id=g>";
    for (int i = 0; i < fitting + 3; ++i) {
        html += "<div class=tall id=i" + std::to_string(i) + ">x</div>";
    }
    CountedGridPage page(html + "<div id=after>y</div></div>",
                         ".g{display:grid;width:200px;grid-template-columns:100px 100px;row-gap:1px}"
                         ".tall{grid-row:span " + std::to_string(span) + "}");
    ASSERT_NE(page.root, nullptr);
    const auto rect_of = [&](int index) { return page.rect("i" + std::to_string(index)); };
    EXPECT_FLOAT_EQ(rect_of(fitting - 1).x, 100.0f);
    EXPECT_FLOAT_EQ(rect_of(fitting - 1).y, last_start);
    for (int index = fitting; index < fitting + 3; ++index) {
        EXPECT_FLOAT_EQ(rect_of(index).x, 0.0f) << index;
        EXPECT_FLOAT_EQ(rect_of(index).y, last_start) << index;
    }
    EXPECT_FLOAT_EQ(page.rect("after").x, 0.0f);
    EXPECT_FLOAT_EQ(page.rect("after").y, static_cast<float>(GridBox::kMaxRows - 1));
    // The cursor passes a row once, and from each one looks at the thousand
    // rows the item would cover: bounded by the limit, not by the items.
    EXPECT_LE(page.steps, static_cast<uint64_t>(GridBox::kMaxRows) * kLimit)
        << page.steps << " track steps for " << (fitting + 4) << " items";
}
