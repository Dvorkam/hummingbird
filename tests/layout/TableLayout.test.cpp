#include <gtest/gtest.h>

#include <functional>
#include <string_view>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagNames.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "layout/table/RenderTable.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/LayoutInvariants.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;
namespace TagNames = Hummingbird::Html::TagNames;
namespace Attr = Hummingbird::Html::AttributeNames;

namespace {
RenderObject* find_render_by_id(RenderObject* node, std::string_view id) {
    if (!node) return nullptr;
    if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        if (const auto* attribute = element->find_attribute("id"); attribute && *attribute == id) return node;
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_render_by_id(child.get(), id)) return found;
    }
    return nullptr;
}
}  // namespace

TEST(TableLayoutTest, AlignsCellsIntoColumns) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row1 = DomFactory::create_element(arena, TagNames::Tr);
    auto cell11 = DomFactory::create_element(arena, TagNames::Td);
    cell11->append_child(DomFactory::create_text(arena, "AAA"));
    auto cell12 = DomFactory::create_element(arena, TagNames::Td);
    cell12->append_child(DomFactory::create_text(arena, "B"));
    row1->append_child(std::move(cell11));
    row1->append_child(std::move(cell12));
    table->append_child(std::move(row1));
    auto row2 = DomFactory::create_element(arena, TagNames::Tr);
    auto cell21 = DomFactory::create_element(arena, TagNames::Td);
    cell21->append_child(DomFactory::create_text(arena, "C"));
    auto cell22 = DomFactory::create_element(arena, TagNames::Td);
    cell22->append_child(DomFactory::create_text(arena, "DDDD"));
    row2->append_child(std::move(cell21));
    row2->append_child(std::move(cell22));
    table->append_child(std::move(row2));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    ASSERT_EQ(render_root->get_children().size(), 1u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    ASSERT_EQ(table_render->get_children().size(), 2u);

    auto* first_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    auto* second_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[1].get());
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(second_row, nullptr);
    ASSERT_EQ(first_row->get_children().size(), 2u);
    ASSERT_EQ(second_row->get_children().size(), 2u);

    auto* cell11_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[0].get());
    auto* cell12_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[1].get());
    auto* cell21_render = dynamic_cast<RenderTableCell*>(second_row->get_children()[0].get());
    auto* cell22_render = dynamic_cast<RenderTableCell*>(second_row->get_children()[1].get());
    ASSERT_NE(cell11_render, nullptr);
    ASSERT_NE(cell12_render, nullptr);
    ASSERT_NE(cell21_render, nullptr);
    ASSERT_NE(cell22_render, nullptr);

    EXPECT_FLOAT_EQ(cell11_render->get_rect().width, 28.0f);
    EXPECT_FLOAT_EQ(cell12_render->get_rect().width, 36.0f);
    EXPECT_FLOAT_EQ(cell21_render->get_rect().width, 28.0f);
    EXPECT_FLOAT_EQ(cell22_render->get_rect().width, 36.0f);

    EXPECT_FLOAT_EQ(cell12_render->get_rect().x, cell11_render->get_rect().width);
    EXPECT_FLOAT_EQ(cell22_render->get_rect().x, cell21_render->get_rect().width);
    EXPECT_FLOAT_EQ(second_row->get_rect().y, first_row->get_rect().height);
}

TEST(TableLayoutTest, BlockChildDoesNotBalloonCellIntrinsicWidth) {
    // Regression for T-LAYOUT-TABLE-INTRINSIC-BLOCK-1: a table cell whose child is
    // display:block must be measured at its content width, not stretched to the
    // 100000px intrinsic-measurement box. Otherwise that column balloons and
    // pushes every later column off-screen (the Hacker News front-page failure:
    // `.votelinks a { display:block }` shoved story titles to x~100032).
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row = DomFactory::create_element(arena, TagNames::Tr);

    auto rank = DomFactory::create_element(arena, TagNames::Td);
    rank->append_child(DomFactory::create_text(arena, "1."));
    row->append_child(std::move(rank));

    // Middle cell: an <a class="vote"> (display:block via CSS) wrapping an empty div.
    auto votelinks = DomFactory::create_element(arena, TagNames::Td);
    auto vote_anchor = DomFactory::create_element(arena, "a");
    vote_anchor->set_attribute("class", "vote");
    vote_anchor->append_child(DomFactory::create_element(arena, "div"));
    votelinks->append_child(std::move(vote_anchor));
    row->append_child(std::move(votelinks));

    auto title = DomFactory::create_element(arena, TagNames::Td);
    title->append_child(DomFactory::create_text(arena, "A story title"));
    row->append_child(std::move(title));

    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser css_parser(".vote { display: block; }");
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* row_render = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(row_render, nullptr);
    ASSERT_EQ(row_render->get_children().size(), 3u);
    auto* title_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[2].get());
    ASSERT_NE(title_cell, nullptr);

    // The title column must sit within the table, not ~100000px to the right.
    EXPECT_LT(title_cell->get_rect().x, 200.0f) << "title column pushed off-screen at x=" << title_cell->get_rect().x;
    // ...and the block-bearing column must not balloon the whole table.
    EXPECT_LT(table_render->get_rect().width, 1000.0f) << "table width ballooned to " << table_render->get_rect().width;
}

TEST(TableLayoutTest, ExpandsColumnsWhenTableIsPercentWidth) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100%");
    auto row1 = DomFactory::create_element(arena, TagNames::Tr);
    auto cell11 = DomFactory::create_element(arena, TagNames::Td);
    cell11->append_child(DomFactory::create_text(arena, "AAA"));
    auto cell12 = DomFactory::create_element(arena, TagNames::Td);
    cell12->append_child(DomFactory::create_text(arena, "B"));
    row1->append_child(std::move(cell11));
    row1->append_child(std::move(cell12));
    table->append_child(std::move(row1));
    auto row2 = DomFactory::create_element(arena, TagNames::Tr);
    auto cell21 = DomFactory::create_element(arena, TagNames::Td);
    cell21->append_child(DomFactory::create_text(arena, "C"));
    auto cell22 = DomFactory::create_element(arena, TagNames::Td);
    cell22->append_child(DomFactory::create_text(arena, "DDDD"));
    row2->append_child(std::move(cell21));
    row2->append_child(std::move(cell22));
    table->append_child(std::move(row2));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    ASSERT_EQ(table_render->get_children().size(), 2u);

    auto* first_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    auto* second_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[1].get());
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(second_row, nullptr);

    auto* cell11_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[0].get());
    auto* cell12_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[1].get());
    auto* cell21_render = dynamic_cast<RenderTableCell*>(second_row->get_children()[0].get());
    auto* cell22_render = dynamic_cast<RenderTableCell*>(second_row->get_children()[1].get());
    ASSERT_NE(cell11_render, nullptr);
    ASSERT_NE(cell12_render, nullptr);
    ASSERT_NE(cell21_render, nullptr);
    ASSERT_NE(cell22_render, nullptr);

    EXPECT_FLOAT_EQ(table_render->get_rect().width, 200.0f);
    EXPECT_FLOAT_EQ(cell11_render->get_rect().width, 96.0f);
    EXPECT_FLOAT_EQ(cell12_render->get_rect().width, 104.0f);
    EXPECT_FLOAT_EQ(cell21_render->get_rect().width, 96.0f);
    EXPECT_FLOAT_EQ(cell22_render->get_rect().width, 104.0f);
}

TEST(TableLayoutTest, NestedPercentWidthTableDoesNotBalloonOuterTable) {
    // HN's header: an outer table whose cell holds `<table width="100%">`. During
    // the outer cell's intrinsic measurement the inner table must act as auto
    // (shrink to content), not fill the ~100000px probe — otherwise the outer
    // table ballooned to ~67000px and pushed the logout link off-screen.
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto outer = DomFactory::create_element(arena, TagNames::Table);
    auto outer_row = DomFactory::create_element(arena, TagNames::Tr);
    auto outer_cell = DomFactory::create_element(arena, TagNames::Td);

    auto inner = DomFactory::create_element(arena, TagNames::Table);
    inner->set_attribute(Attr::Width, "100%");
    auto inner_row = DomFactory::create_element(arena, TagNames::Tr);
    auto inner_cell = DomFactory::create_element(arena, TagNames::Td);
    inner_cell->append_child(DomFactory::create_text(arena, "logout"));
    inner_row->append_child(std::move(inner_cell));
    inner->append_child(std::move(inner_row));
    outer_cell->append_child(std::move(inner));
    outer_row->append_child(std::move(outer_cell));
    outer->append_child(std::move(outer_row));
    body->append_child(std::move(outer));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 1024, 400};
    render_root->layout(context, viewport);

    auto* outer_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(outer_render, nullptr);
    EXPECT_LT(outer_render->get_rect().width, 1024.0f) << "outer table ballooned to " << outer_render->get_rect().width;
}

TEST(TableLayoutTest, ColspanExpandsColumnWidths) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row1 = DomFactory::create_element(arena, TagNames::Tr);
    auto cell11 = DomFactory::create_element(arena, TagNames::Td);
    cell11->append_child(DomFactory::create_text(arena, "A"));
    auto cell12 = DomFactory::create_element(arena, TagNames::Td);
    cell12->append_child(DomFactory::create_text(arena, "BB"));
    auto cell13 = DomFactory::create_element(arena, TagNames::Td);
    cell13->append_child(DomFactory::create_text(arena, "CCC"));
    row1->append_child(std::move(cell11));
    row1->append_child(std::move(cell12));
    row1->append_child(std::move(cell13));
    table->append_child(std::move(row1));

    auto row2 = DomFactory::create_element(arena, TagNames::Tr);
    auto cell21 = DomFactory::create_element(arena, TagNames::Td);
    cell21->set_attribute(Attr::ColSpan, "3");
    cell21->append_child(DomFactory::create_text(arena, "WIDE TEXT"));
    row2->append_child(std::move(cell21));
    table->append_child(std::move(row2));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* first_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    auto* second_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[1].get());
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(second_row, nullptr);

    auto* cell11_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[0].get());
    auto* cell12_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[1].get());
    auto* cell13_render = dynamic_cast<RenderTableCell*>(first_row->get_children()[2].get());
    auto* cell21_render = dynamic_cast<RenderTableCell*>(second_row->get_children()[0].get());
    ASSERT_NE(cell11_render, nullptr);
    ASSERT_NE(cell12_render, nullptr);
    ASSERT_NE(cell13_render, nullptr);
    ASSERT_NE(cell21_render, nullptr);

    EXPECT_NEAR(cell11_render->get_rect().width, 17.333334f, 0.001f);
    EXPECT_NEAR(cell12_render->get_rect().width, 25.333334f, 0.001f);
    EXPECT_NEAR(cell13_render->get_rect().width, 33.333332f, 0.001f);
    EXPECT_FLOAT_EQ(cell21_render->get_rect().width, 76.0f);
}

TEST(TableLayoutTest, AlignDoesNotInflateIntrinsicWidths) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto cell1 = DomFactory::create_element(arena, TagNames::Td);
    cell1->set_attribute(Attr::Align, "center");
    cell1->append_child(DomFactory::create_text(arena, "HELLO"));
    auto cell2 = DomFactory::create_element(arena, TagNames::Td);
    cell2->append_child(DomFactory::create_text(arena, "B"));
    row->append_child(std::move(cell1));
    row->append_child(std::move(cell2));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 400, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* row_render = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(row_render, nullptr);
    ASSERT_EQ(row_render->get_children().size(), 2u);

    auto* cell1_render = dynamic_cast<RenderTableCell*>(row_render->get_children()[0].get());
    auto* cell2_render = dynamic_cast<RenderTableCell*>(row_render->get_children()[1].get());
    ASSERT_NE(cell1_render, nullptr);
    ASSERT_NE(cell2_render, nullptr);

    EXPECT_FLOAT_EQ(table_render->get_rect().width, 56.0f);
    EXPECT_FLOAT_EQ(cell1_render->get_rect().width, 44.0f);
    EXPECT_FLOAT_EQ(cell2_render->get_rect().width, 12.0f);
}

TEST(TableLayoutTest, AlignsBlockChildrenInCells) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100");
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto cell = DomFactory::create_element(arena, TagNames::Td);
    cell->set_attribute(Attr::Align, "right");
    auto block = DomFactory::create_element(arena, TagNames::Div);
    block->set_attribute(Attr::Width, "20");
    block->append_child(DomFactory::create_text(arena, "X"));
    cell->append_child(std::move(block));
    row->append_child(std::move(cell));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* row_render = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(row_render, nullptr);
    auto* cell_render = dynamic_cast<RenderTableCell*>(row_render->get_children()[0].get());
    ASSERT_NE(cell_render, nullptr);
    ASSERT_FALSE(cell_render->get_children().empty());

    EXPECT_FLOAT_EQ(cell_render->get_rect().width, 100.0f);
    const auto& block_rect = cell_render->get_children()[0]->get_rect();
    EXPECT_FLOAT_EQ(block_rect.width, 20.0f);
    EXPECT_FLOAT_EQ(block_rect.x, 78.0f);
}

TEST(TableLayoutTest, RespectsFiftyFiftyCellWidthHintsOnPercentTable) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100%");

    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto first = DomFactory::create_element(arena, TagNames::Td);
    first->set_attribute(Attr::Width, "50%");
    first->append_child(DomFactory::create_text(arena, "A"));
    auto second = DomFactory::create_element(arena, TagNames::Td);
    second->set_attribute(Attr::Width, "50%");
    second->append_child(DomFactory::create_text(arena, "LONGER-CELL"));
    row->append_child(std::move(first));
    row->append_child(std::move(second));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 320, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* row_render = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(row_render, nullptr);
    ASSERT_EQ(row_render->get_children().size(), 2u);

    auto* first_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[0].get());
    auto* second_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[1].get());
    ASSERT_NE(first_cell, nullptr);
    ASSERT_NE(second_cell, nullptr);

    EXPECT_FLOAT_EQ(table_render->get_rect().width, 320.0f);
    EXPECT_FLOAT_EQ(first_cell->get_rect().width, 160.0f);
    EXPECT_FLOAT_EQ(second_cell->get_rect().width, 160.0f);
}

TEST(TableLayoutTest, KeepsColumnsReadableWithMixedInlineContentAndPercentHints) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100%");

    auto row1 = DomFactory::create_element(arena, TagNames::Tr);
    auto row1c1 = DomFactory::create_element(arena, TagNames::Td);
    row1c1->set_attribute(Attr::Width, "50%");
    row1c1->append_child(DomFactory::create_text(arena, "Short"));
    auto row1c2 = DomFactory::create_element(arena, TagNames::Td);
    row1c2->set_attribute(Attr::Width, "50%");
    row1c2->append_child(DomFactory::create_text(arena, "Longer text sample"));
    row1->append_child(std::move(row1c1));
    row1->append_child(std::move(row1c2));
    table->append_child(std::move(row1));

    auto row2 = DomFactory::create_element(arena, TagNames::Tr);
    auto row2c1 = DomFactory::create_element(arena, TagNames::Td);
    auto block = DomFactory::create_element(arena, TagNames::Div);
    block->set_attribute(Attr::Width, "140");
    block->append_child(DomFactory::create_text(arena, "Inline+block"));
    row2c1->append_child(std::move(block));
    auto row2c2 = DomFactory::create_element(arena, TagNames::Td);
    row2c2->append_child(DomFactory::create_text(arena, "B"));
    row2->append_child(std::move(row2c1));
    row2->append_child(std::move(row2c2));
    table->append_child(std::move(row2));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 480, 240};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    ASSERT_EQ(table_render->get_children().size(), 2u);
    auto* first_row = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(first_row, nullptr);
    ASSERT_EQ(first_row->get_children().size(), 2u);
    auto* first_cell = dynamic_cast<RenderTableCell*>(first_row->get_children()[0].get());
    auto* second_cell = dynamic_cast<RenderTableCell*>(first_row->get_children()[1].get());
    ASSERT_NE(first_cell, nullptr);
    ASSERT_NE(second_cell, nullptr);

    EXPECT_FLOAT_EQ(table_render->get_rect().width, 480.0f);
    EXPECT_GE(first_cell->get_rect().width, 240.0f);
    EXPECT_GE(second_cell->get_rect().width, 240.0f);
}

TEST(TableLayoutTest, NormalizesOvercommittedPercentHints) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100%");

    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto first = DomFactory::create_element(arena, TagNames::Td);
    first->set_attribute(Attr::Width, "70%");
    first->append_child(DomFactory::create_text(arena, "Short"));
    auto second = DomFactory::create_element(arena, TagNames::Td);
    second->set_attribute(Attr::Width, "70%");
    second->append_child(DomFactory::create_text(arena, "Also short"));
    row->append_child(std::move(first));
    row->append_child(std::move(second));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* row_render = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(row_render, nullptr);
    ASSERT_EQ(row_render->get_children().size(), 2u);

    auto* first_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[0].get());
    auto* second_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[1].get());
    ASSERT_NE(first_cell, nullptr);
    ASSERT_NE(second_cell, nullptr);

    EXPECT_FLOAT_EQ(table_render->get_rect().width, 300.0f);
    EXPECT_NEAR(first_cell->get_rect().width, 150.0f, 0.01f);
    EXPECT_NEAR(second_cell->get_rect().width, 150.0f, 0.01f);
}

TEST(TableLayoutTest, RespectsAbsoluteCellWidthHintsOnPercentTable) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100%");

    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto first = DomFactory::create_element(arena, TagNames::Td);
    first->set_attribute(Attr::Width, "180");
    first->append_child(DomFactory::create_text(arena, "A"));
    auto second = DomFactory::create_element(arena, TagNames::Td);
    second->append_child(DomFactory::create_text(arena, "B"));
    row->append_child(std::move(first));
    row->append_child(std::move(second));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 300, 200};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* row_render = dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get());
    ASSERT_NE(row_render, nullptr);
    ASSERT_EQ(row_render->get_children().size(), 2u);

    auto* first_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[0].get());
    auto* second_cell = dynamic_cast<RenderTableCell*>(row_render->get_children()[1].get());
    ASSERT_NE(first_cell, nullptr);
    ASSERT_NE(second_cell, nullptr);

    EXPECT_FLOAT_EQ(table_render->get_rect().width, 300.0f);
    EXPECT_GE(first_cell->get_rect().width, 180.0f);
    EXPECT_LE(first_cell->get_rect().width, 288.0f);
    EXPECT_GT(second_cell->get_rect().width, 0.0f);
    EXPECT_NEAR(second_cell->get_rect().x, first_cell->get_rect().width, 0.01f);
    EXPECT_LE(first_cell->get_rect().width + second_cell->get_rect().width, table_render->get_rect().width);
}

TEST(TableLayoutTest, KeepsMixedSectionRowsAlignedWithAbsoluteAndPercentHints) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute(Attr::Width, "100%");

    auto thead = DomFactory::create_element(arena, TagNames::Thead);
    auto head_row = DomFactory::create_element(arena, TagNames::Tr);
    auto head_first = DomFactory::create_element(arena, TagNames::Th);
    head_first->append_child(DomFactory::create_text(arena, "Name"));
    auto head_second = DomFactory::create_element(arena, TagNames::Th);
    head_second->append_child(DomFactory::create_text(arena, "Description"));
    head_row->append_child(std::move(head_first));
    head_row->append_child(std::move(head_second));
    thead->append_child(std::move(head_row));
    table->append_child(std::move(thead));

    auto tbody = DomFactory::create_element(arena, TagNames::Tbody);
    auto row1 = DomFactory::create_element(arena, TagNames::Tr);
    auto row1_first = DomFactory::create_element(arena, TagNames::Td);
    row1_first->set_attribute(Attr::Width, "180");
    row1_first->append_child(DomFactory::create_text(arena, "Fixed column"));
    auto row1_second = DomFactory::create_element(arena, TagNames::Td);
    row1_second->set_attribute(Attr::Width, "70%");
    row1_second->append_child(DomFactory::create_text(arena, "Longer content that should stay readable."));
    row1->append_child(std::move(row1_first));
    row1->append_child(std::move(row1_second));
    tbody->append_child(std::move(row1));

    auto row2 = DomFactory::create_element(arena, TagNames::Tr);
    auto row2_first = DomFactory::create_element(arena, TagNames::Td);
    row2_first->append_child(DomFactory::create_text(arena, "Short"));
    auto row2_second = DomFactory::create_element(arena, TagNames::Td);
    row2_second->append_child(DomFactory::create_text(arena, "Second row still aligns to same split."));
    row2->append_child(std::move(row2_first));
    row2->append_child(std::move(row2_second));
    tbody->append_child(std::move(row2));
    table->append_child(std::move(tbody));
    body->append_child(std::move(table));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 520, 260};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    ASSERT_EQ(table_render->get_children().size(), 2u);

    auto* section_head = dynamic_cast<RenderTableSection*>(table_render->get_children()[0].get());
    auto* section_body = dynamic_cast<RenderTableSection*>(table_render->get_children()[1].get());
    ASSERT_NE(section_head, nullptr);
    ASSERT_NE(section_body, nullptr);
    ASSERT_EQ(section_head->get_children().size(), 1u);
    ASSERT_EQ(section_body->get_children().size(), 2u);

    auto* head_row_render = dynamic_cast<RenderTableRow*>(section_head->get_children()[0].get());
    auto* body_row_render = dynamic_cast<RenderTableRow*>(section_body->get_children()[0].get());
    ASSERT_NE(head_row_render, nullptr);
    ASSERT_NE(body_row_render, nullptr);
    ASSERT_EQ(head_row_render->get_children().size(), 2u);
    ASSERT_EQ(body_row_render->get_children().size(), 2u);

    auto* head_second_cell = dynamic_cast<RenderTableCell*>(head_row_render->get_children()[1].get());
    auto* body_first_cell = dynamic_cast<RenderTableCell*>(body_row_render->get_children()[0].get());
    auto* body_second_cell = dynamic_cast<RenderTableCell*>(body_row_render->get_children()[1].get());
    ASSERT_NE(head_second_cell, nullptr);
    ASSERT_NE(body_first_cell, nullptr);
    ASSERT_NE(body_second_cell, nullptr);

    EXPECT_GE(table_render->get_rect().width, 520.0f);
    EXPECT_GE(body_first_cell->get_rect().width, 180.0f);
    EXPECT_NEAR(body_second_cell->get_rect().x, body_first_cell->get_rect().width, 0.01f);
    EXPECT_NEAR(head_second_cell->get_rect().x, body_second_cell->get_rect().x, 0.01f);
    EXPECT_LE(body_first_cell->get_rect().width + body_second_cell->get_rect().width, table_render->get_rect().width);
}

// T-LAYOUT-AUTO-WIDTH-BALLOON-1, the table half.
//
// A cell's intrinsic width is measured by laying it out at a 100000px probe and
// then deriving a width from its content. That derivation existed in THREE
// places — max_content_width, BlockBox's shrink-to-fit, and here — and all three
// added the child's laid-out x, which is a placement decision made against the
// probe. A child centred with `margin: 0 auto` therefore sits at x ≈ 50000 and
// reports ~50000px of content.
//
// One cell measuring wrong is then summed across the row, which is how the
// reported Wikipedia `<th class='navbox-title'>` reached 303014px.
TEST(TableLayoutTest, ACentredChildDoesNotBalloonItsCell) {
    Hummingbird::Core::ArenaAllocator arena(8192);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto cell = DomFactory::create_element(arena, TagNames::Td);
    cell->set_attribute("id", "cell");
    auto centred = DomFactory::create_element(arena, TagNames::Div);
    centred->set_attribute("id", "centred");
    cell->append_child(std::move(centred));
    row->append_child(std::move(cell));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, td, div { margin: 0; padding: 0; }"
        "#centred { width: 164px; height: 32px; margin: 0 auto; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 400, 200});

    std::function<RenderObject*(RenderObject*)> find_cell = [&](RenderObject* node) -> RenderObject* {
        if (!node) return nullptr;
        if (const auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
            if (const auto* id = element->find_attribute("id"); id && *id == "cell") return node;
        }
        for (const auto& child : node->get_children()) {
            if (auto* found = find_cell(child.get())) return found;
        }
        return nullptr;
    };
    auto* laid_out = find_cell(render_root.get());
    ASSERT_NE(laid_out, nullptr);
    EXPECT_LE(laid_out->get_rect().width, 400.0f)
        << "the cell ballooned to " << laid_out->get_rect().width << "px from a 164px child";
}

// --- T-LAYOUT-TABLE-NO-SHRINK-1 ----------------------------------------------
//
// Automatic table layout could only ever GROW columns: apply_target_width
// returned immediately when the max-content sum already exceeded the target, so
// a table whose content did not fit simply kept its max-content width. A
// Wikipedia navbox holding one long unwrappable line laid out 125000px wide
// inside a 1000px viewport.
//
// CSS 2.1 §17.5.2.2 wants each column between its min-content and max-content
// width, sharing the space in proportion to what it wanted beyond its minimum.
namespace {
// A cell holding `count` links, each a long word, so its max-content width is
// far wider than any viewport while its min-content is one word.
Hummingbird::Core::ArenaPtr<Element> build_wide_row_table(Hummingbird::Core::ArenaAllocator& arena, int count) {
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto cell = DomFactory::create_element(arena, TagNames::Td);
    cell->set_attribute("id", "wide");
    for (int i = 0; i < count; ++i) {
        auto link = DomFactory::create_element(arena, "a");
        link->append_child(DomFactory::create_text(arena, "SolarEclipseOfMarch1970"));
        cell->append_child(std::move(link));
    }
    row->append_child(std::move(cell));
    table->append_child(std::move(row));
    body->append_child(std::move(table));
    return body;
}
}  // namespace

TEST(TableLayoutTest, ATableTooWideForItsSpaceShrinksInsteadOfOverflowing) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = build_wide_row_table(arena, 400);

    Parser parser("body, table, tr, td, a { margin: 0; padding: 0; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    const Rect viewport{0, 0, 1000, 600};
    render_root->layout(context, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    // Before the fix this was ~86000px: the max-content width, unconstrained.
    EXPECT_LE(table_render->get_rect().width, viewport.width)
        << "the table laid out at " << table_render->get_rect().width << "px in a 1000px viewport";
}

// The other end of the rule: a column is never squeezed below its min-content,
// because that would not make the table fit either — it would only push the
// text outside its own cell. Here one unbreakable word is wider than the
// viewport, so the table is ALLOWED to overflow, and must do so at min-content
// rather than at max-content.
TEST(TableLayoutTest, AColumnIsNeverSqueezedBelowItsMinContent) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto cell = DomFactory::create_element(arena, TagNames::Td);
    cell->set_attribute("id", "wide");
    // One unbreakable token, far wider than the tiny viewport below.
    cell->append_child(DomFactory::create_text(arena, "Supercalifragilisticexpialidocious"));
    row->append_child(std::move(cell));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser("body, table, tr, td { margin: 0; padding: 0; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 40, 200});

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    // It cannot fit, so it overflows — but only as far as the word demands, and
    // it must not collapse to nothing.
    EXPECT_GT(table_render->get_rect().width, 40.0f) << "an unbreakable word must not be squeezed below itself";
}

// A table that already FITS must be untouched: the shrink path is only for the
// case that does not fit, and a regression here would resize every table on
// every page.
TEST(TableLayoutTest, ATableThatFitsIsNotShrunk) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = build_wide_row_table(arena, 2);

    Parser parser("body, table, tr, td, a { margin: 0; padding: 0; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 1000, 600});

    auto* table_render = dynamic_cast<RenderTable*>(render_root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    auto* cell = dynamic_cast<RenderTableCell*>(
        dynamic_cast<RenderTableRow*>(table_render->get_children()[0].get())->get_children()[0].get());
    ASSERT_NE(cell, nullptr);
    // Two short links on one line: this fits easily, so the cell keeps its
    // natural width rather than being wrapped or stretched.
    EXPECT_GT(cell->get_rect().width, 0.0f);
    EXPECT_LE(cell->get_rect().width, 1000.0f);
    EXPECT_EQ(cell->get_rect().height, 16.0f) << "it must still be one line, not wrapped by a spurious shrink";
}

// T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1.
//
// `width` on a `<td>`/`<th>` is a hint the COLUMN algorithm reads; the column
// width it produces is then the cell's width. Applying the declaration a second
// time while laying the cell out resolves it twice — and for a percentage the
// second resolution is against the width the first one produced.
//
// Wikipedia's navbox group cells carry `width: 1%`. The column was correctly
// sized to the cell's min-content (112px here), and the cell then took 1% OF
// THAT — 1.12px of content inside 32px of padding, so every label overflowed its
// own cell. Reported live as `rect=(71.6667,403 32.8389x54)`, which is exactly
// 32 + 1% of 112.
TEST(TableLayoutTest, APercentWidthCellIsNotResolvedTwice) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto group = DomFactory::create_element(arena, TagNames::Th);
    group->set_attribute("id", "group");
    group->append_child(DomFactory::create_text(arena, "Performers"));
    auto list = DomFactory::create_element(arena, TagNames::Td);
    list->set_attribute("id", "list");
    for (int i = 0; i < 60; ++i) {
        auto link = DomFactory::create_element(arena, "a");
        link->append_child(DomFactory::create_text(arena, "SomePerformerName"));
        list->append_child(std::move(link));
    }
    row->append_child(std::move(group));
    row->append_child(std::move(list));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, th, td, a { margin: 0; padding: 0; }"
        "#group { width: 1%; padding: 4px 16px; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext ctx;

    auto* cell = dynamic_cast<RenderTableCell*>(find_render_by_id(root.get(), "group"));
    ASSERT_NE(cell, nullptr);
    const float min_width = cell->measure_min_intrinsic_width(ctx);
    ASSERT_GT(min_width, 32.0f) << "the label must measure wider than its own padding, or the case is vacuous";

    root->layout(ctx, Rect{0, 0, 400, 600});
    EXPECT_LAYOUT_INVARIANTS(*root, (Rect{0, 0, 400, 600}));

    auto* laid_out = find_render_by_id(root.get(), "group");
    ASSERT_NE(laid_out, nullptr);
    // The label must fit inside its cell rather than spilling out of it.
    EXPECT_GE(laid_out->get_rect().width, min_width)
        << "the cell collapsed to " << laid_out->get_rect().width << "px, below its own min-content of " << min_width;
}

// A CSS percentage table width must resolve against the containing block, not
// be used as a pixel count.
//
// `resolve_table_target_width` returned `style->width->percent` directly, so
// `width: 100%` asked for a 100-PIXEL table. That was invisible while a target
// width could only GROW a table — a 100px target never widens a wider one — and
// turned into a squeeze the moment the target also became the shrink ceiling
// (T-LAYOUT-TABLE-NO-SHRINK-1). Wikipedia's navbox is `width: 100%`, and it
// collapsed from the full 960px page width to its 341px min-content.
TEST(TableLayoutTest, APercentTableWidthResolvesAgainstItsContainer) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute("id", "navbox");
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto label = DomFactory::create_element(arena, TagNames::Th);
    label->append_child(DomFactory::create_text(arena, "Performers"));
    auto list = DomFactory::create_element(arena, TagNames::Td);
    list->append_child(DomFactory::create_text(arena, "A Sun"));
    row->append_child(std::move(label));
    row->append_child(std::move(list));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, th, td { margin: 0; padding: 0; }"
        "#navbox { width: 100%; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext ctx;
    root->layout(ctx, Rect{0, 0, 960, 600});

    auto* table_render = dynamic_cast<RenderTable*>(root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    // Its content is a few short words, so anything near 960 can only have come
    // from the percentage resolving; anything near 100 is the raw number.
    EXPECT_NEAR(table_render->get_rect().width, 960.0f, 1.0f)
        << "the table laid out at " << table_render->get_rect().width << "px in a 960px container";
}

// A percentage column width must not force the table past its container.
//
// Built from the reported markup rather than an idealised version of it: a
// Wikipedia navbox row is a `width: 1%` group cell beside a `width: 100%` list
// cell, inside a `width: 100%` table. Those three declarations together are the
// case, and no simplified fixture reproduces it.
//
// Percentage hints were briefly treated as FLOORS on the shrink, so the list
// column's floor became ~99% of the table and the group column's real
// min-content pushed the total past the target. The shrink concluded it could
// not fit, fell back to the minimums, and the navbox overflowed the page —
// reported live as a 1109px title cell in a 960px container.
TEST(TableLayoutTest, APercentColumnHintDoesNotForceTheTablePastItsContainer) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute("id", "navbox");
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto group = DomFactory::create_element(arena, TagNames::Th);
    group->set_attribute("id", "group");
    group->append_child(DomFactory::create_text(arena, "Performers"));
    auto list = DomFactory::create_element(arena, TagNames::Td);
    list->set_attribute("id", "list");
    for (int i = 0; i < 40; ++i) {
        auto link = DomFactory::create_element(arena, "a");
        link->append_child(DomFactory::create_text(arena, "SomePerformerName"));
        list->append_child(std::move(link));
    }
    row->append_child(std::move(group));
    row->append_child(std::move(list));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, th, td, a { margin: 0; padding: 0; }"
        "#navbox { width: 100%; }"
        "#group { width: 1%; padding: 4px 16px; }"
        "#list { width: 100%; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext ctx;
    const Rect viewport{0, 0, 960, 600};
    root->layout(ctx, viewport);

    auto* table_render = dynamic_cast<RenderTable*>(root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    EXPECT_LE(table_render->get_rect().width, viewport.width + 0.5f)
        << "the navbox overflowed its container at " << table_render->get_rect().width << "px";
    // ...and it should genuinely FILL it, not collapse — `width: 100%` still means something.
    EXPECT_GT(table_render->get_rect().width, viewport.width * 0.9f)
        << "the navbox collapsed to " << table_render->get_rect().width << "px";
}

// T-LAYOUT-ALIGN-INFLATES-INTRINSIC-1.
//
// Alignment never affects an intrinsic size: it distributes free space, and an
// intrinsic measurement asks how much space the content NEEDS. BlockBox
// neutralised `text-align` during a measuring pass — but made an exception for a
// box with an explicit `width`, on the reasoning that such a box is measured at
// its real width rather than at a probe.
//
// That stopped being true for table cells, whose `width` is owned by the column
// algorithm and therefore ignored during their own layout: the cell is measured
// at the full 100000px probe while still carrying the `width` that suppressed
// the guard. Wikipedia's `.navbox-group` is `text-align: right; width: 1%`, so
// its label was pushed to x≈99948 and the column reported a max-content width of
// exactly 100000 — which then took nearly the whole shrink budget and squeezed
// the real content column to its minimum.
//
// The two declarations TOGETHER are the case; either alone is harmless.
TEST(TableLayoutTest, RightAlignedCellWithAWidthDoesNotReportTheProbeAsItsMaxContent) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute("id", "navbox");
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto group = DomFactory::create_element(arena, TagNames::Th);
    group->set_attribute("id", "group");
    group->append_child(DomFactory::create_text(arena, "Former"));
    auto list = DomFactory::create_element(arena, TagNames::Td);
    list->set_attribute("id", "list");
    for (int i = 0; i < 30; ++i) {
        auto link = DomFactory::create_element(arena, "a");
        link->append_child(DomFactory::create_text(arena, "Anthony Neely"));
        list->append_child(std::move(link));
    }
    row->append_child(std::move(group));
    row->append_child(std::move(list));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, th, td, a { margin: 0; padding: 0; }"
        "#navbox { width: 100%; }"
        // Both declarations, exactly as the page has them.
        "#group { width: 1%; text-align: right; padding: 4px 16px; }"
        "#list { width: 100%; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext ctx;
    root->layout(ctx, Rect{0, 0, 960, 600});

    auto* group_cell = find_render_by_id(root.get(), "group");
    auto* list_cell = find_render_by_id(root.get(), "list");
    ASSERT_NE(group_cell, nullptr);
    ASSERT_NE(list_cell, nullptr);

    // The label column holds one short word: it must stay narrow, and the
    // content column must get the space. Before the fix the label column took
    // 361px of a 478px table while the list was squeezed to 117px.
    EXPECT_LT(group_cell->get_rect().width, 200.0f)
        << "the label column took " << group_cell->get_rect().width << "px for one short word";
    EXPECT_GT(list_cell->get_rect().width, group_cell->get_rect().width)
        << "the content column (" << list_cell->get_rect().width << "px) lost to the label column ("
        << group_cell->get_rect().width << "px)";
}

// RenderListItem has its own copy of block inline-flow layout. If it applies
// inherited right alignment during a max-content probe, its short label lands
// near x=100000 and the recursive intrinsic-width walk treats that placement as
// content. This is the list-shaped sibling of the cell regression above.
TEST(TableLayoutTest, RightAlignedListItemDoesNotInflateIntrinsicWidths) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute("id", "navbox");
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto group = DomFactory::create_element(arena, TagNames::Th);
    group->set_attribute("id", "group");
    auto items = DomFactory::create_element(arena, TagNames::Ul);
    auto item = DomFactory::create_element(arena, TagNames::Li);
    item->append_child(DomFactory::create_text(arena, "Former"));
    items->append_child(std::move(item));
    group->append_child(std::move(items));
    auto content = DomFactory::create_element(arena, TagNames::Td);
    content->set_attribute("id", "content");
    content->append_child(DomFactory::create_text(arena, "A much wider content column that should receive the room"));
    row->append_child(std::move(group));
    row->append_child(std::move(content));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, th, td, ul, li { margin: 0; padding: 0; }"
        "#navbox { width: 100%; }"
        "#group { width: 1%; text-align: right; }"
        "li { list-style: none; }"
        "#content { width: 100%; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext context;
    root->layout(context, Rect{0, 0, 960, 600});
    EXPECT_LAYOUT_INVARIANTS(*root, (Rect{0, 0, 960, 600}));

    auto* group_cell = find_render_by_id(root.get(), "group");
    auto* content_cell = find_render_by_id(root.get(), "content");
    ASSERT_NE(group_cell, nullptr);
    ASSERT_NE(content_cell, nullptr);
    EXPECT_LT(group_cell->get_rect().width, 200.0f)
        << "one list label inflated its column to " << group_cell->get_rect().width << "px";
    EXPECT_GT(content_cell->get_rect().width, group_cell->get_rect().width);
}

// A PADDED cell's min-content must still be its longest word.
//
// The min-content pass measures at the smallest positive width. With
// `padding: 4px 8px` that band becomes `probe - 16`, clamped to zero — and zero
// is the "never wrap" sentinel, so the text laid out unwrapped and the cell
// reported its MAX-content as its minimum. The column could then not be shrunk
// below it, and Wikipedia's message boxes overflowed a 1024px viewport by 215px
// (`content=1196.27` against `ceiling=949` in the column trace).
//
// The padding is the whole point of the fixture: without it the bug does not
// appear, because the band never reaches zero.
TEST(TableLayoutTest, APaddedCellsMinContentIsItsLongestWordNotItsWholeLine) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20, 32);
    auto body = DomFactory::create_element(arena, TagNames::Body);
    auto table = DomFactory::create_element(arena, TagNames::Table);
    table->set_attribute("id", "ambox");
    auto row = DomFactory::create_element(arena, TagNames::Tr);
    auto image = DomFactory::create_element(arena, TagNames::Td);
    image->set_attribute("id", "image");
    auto text = DomFactory::create_element(arena, TagNames::Td);
    text->set_attribute("id", "text");
    text->append_child(DomFactory::create_text(
        arena,
        "This article documents a current event. Information may change rapidly as the event progresses, and "
        "initial news reports may be unreliable."));
    row->append_child(std::move(image));
    row->append_child(std::move(text));
    table->append_child(std::move(row));
    body->append_child(std::move(table));

    Parser parser(
        "body, table, tr, td { margin: 0; padding: 0; }"
        "#text { width: 100%; padding: 4px 8px; }"
        "#image { padding: 2px 0 2px 8px; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);
    Hummingbird::Test::TestGraphicsContext ctx;

    auto* cell = dynamic_cast<RenderTableCell*>(find_render_by_id(root.get(), "text"));
    ASSERT_NE(cell, nullptr);
    const float min_width = cell->measure_min_intrinsic_width(ctx);
    const float max_width = cell->measure_intrinsic_width(ctx);
    EXPECT_FALSE(Metrics::cached_cell_intrinsic_width(*cell, true).has_value());
    EXPECT_FALSE(Metrics::cached_cell_intrinsic_width(*cell, false).has_value());
    {
        Metrics::ProbePassScope pass;
        EXPECT_FLOAT_EQ(cell->measure_min_intrinsic_width(ctx), min_width);
        EXPECT_FLOAT_EQ(cell->measure_intrinsic_width(ctx), max_width);
        const auto calls = RenderObject::layout_call_count();
        EXPECT_FLOAT_EQ(cell->measure_min_intrinsic_width(ctx), min_width);
        EXPECT_FLOAT_EQ(cell->measure_intrinsic_width(ctx), max_width);
        EXPECT_EQ(RenderObject::layout_call_count(), calls);
    }
    EXPECT_FALSE(Metrics::cached_cell_intrinsic_width(*cell, true).has_value());
    EXPECT_FALSE(Metrics::cached_cell_intrinsic_width(*cell, false).has_value());
    ASSERT_GT(max_width, 500.0f) << "the sentence must be long, or the case is vacuous";
    EXPECT_LT(min_width, max_width * 0.5f) << "min-content came back as " << min_width << " against a max-content of "
                                           << max_width << " — the text did not wrap";

    // And end to end: the table fits a viewport far narrower than its max-content.
    root->layout(ctx, Rect{0, 0, 1024, 600});
    EXPECT_LAYOUT_INVARIANTS(*root, (Rect{0, 0, 1024, 600}));
    auto* table_render = dynamic_cast<RenderTable*>(root->get_children()[0].get());
    ASSERT_NE(table_render, nullptr);
    EXPECT_LE(table_render->get_rect().width, 1024.0f)
        << "the message box overflowed at " << table_render->get_rect().width << "px";
}
