#include <gtest/gtest.h>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "html/HtmlTagNames.h"
#include "layout/TreeBuilder.h"
#include "layout/formatting/RenderListItem.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;

TEST(ListItemLayoutTest, GeneratesMarkerLeftOfContent) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    li->append_child(DomFactory::create_text(arena, "Item"));
    ul->append_child(std::move(li));
    body->append_child(std::move(ul));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    ASSERT_EQ(render_root->get_children().size(), 1u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& ul_box = render_root->get_children()[0];
    ASSERT_EQ(ul_box->get_children().size(), 1u);
    auto* list_item = dynamic_cast<RenderListItem*>(ul_box->get_children()[0].get());
    ASSERT_NE(list_item, nullptr);

    const auto& marker = list_item->marker_rect();
    ASSERT_GT(marker.width, 0.0f);

    const auto& text_rect = list_item->get_children()[0]->get_rect();
    EXPECT_LT(marker.x + marker.width, text_rect.x);
}

TEST(ListItemLayoutTest, SuppressesMarkerWhenListStyleNone) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    li->append_child(DomFactory::create_text(arena, "Item"));
    ul->append_child(std::move(li));
    body->append_child(std::move(ul));

    Parser parser("ul { list-style: none; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& ul_box = render_root->get_children()[0];
    auto* list_item = dynamic_cast<RenderListItem*>(ul_box->get_children()[0].get());
    ASSERT_NE(list_item, nullptr);

    const auto& marker = list_item->marker_rect();
    EXPECT_FLOAT_EQ(marker.width, 0.0f);

    const auto& text_rect = list_item->get_children()[0]->get_rect();
    EXPECT_FLOAT_EQ(text_rect.x, 0.0f);
}

TEST(ListItemLayoutTest, InlineThenBlockAdvancesCursor) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    li->append_child(DomFactory::create_text(arena, "Item"));
    auto div = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Div);
    div->append_child(DomFactory::create_text(arena, "Block"));
    li->append_child(std::move(div));
    ul->append_child(std::move(li));
    body->append_child(std::move(ul));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);
    ASSERT_EQ(render_root->get_children().size(), 1u);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& ul_box = render_root->get_children()[0];
    ASSERT_EQ(ul_box->get_children().size(), 1u);
    auto* list_item = dynamic_cast<RenderListItem*>(ul_box->get_children()[0].get());
    ASSERT_NE(list_item, nullptr);
    ASSERT_GE(list_item->get_children().size(), 2u);

    const auto& text_rect = list_item->get_children()[0]->get_rect();
    const auto& block_rect = list_item->get_children()[1]->get_rect();
    EXPECT_GT(block_rect.y, text_rect.y);
}

TEST(ListItemLayoutTest, InlineRunsShareLineWithinListItem) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    li->append_child(DomFactory::create_text(arena, "Hello"));
    li->append_child(DomFactory::create_text(arena, "World"));
    ul->append_child(std::move(li));
    body->append_child(std::move(ul));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& ul_box = render_root->get_children()[0];
    auto* list_item = dynamic_cast<RenderListItem*>(ul_box->get_children()[0].get());
    ASSERT_NE(list_item, nullptr);
    ASSERT_GE(list_item->get_children().size(), 2u);

    const auto& first_rect = list_item->get_children()[0]->get_rect();
    const auto& second_rect = list_item->get_children()[1]->get_rect();
    EXPECT_EQ(first_rect.y, second_rect.y);
    EXPECT_GT(second_rect.x, first_rect.x);
}

TEST(ListItemLayoutTest, UsesWiderMarkerForOrderedList) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    auto ol = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ol);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    li->append_child(DomFactory::create_text(arena, "Item"));
    ol->append_child(std::move(li));
    body->append_child(std::move(ol));

    Stylesheet sheet;
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 200, 200};
    render_root->layout(context, viewport);

    const auto& ol_box = render_root->get_children()[0];
    auto* list_item = dynamic_cast<RenderListItem*>(ol_box->get_children()[0].get());
    ASSERT_NE(list_item, nullptr);

    const auto& marker = list_item->marker_rect();
    EXPECT_GT(marker.width, kListMarkerSizePx);
}

// A list item is a block-level box, and `max-width` applies to it like to any
// other (CSS 2.1 10.4). Its layout asked the shared resolver for `width` and
// `min-width` only -- a policy carried over from before the resolver knew
// `max-width` at all -- so `li { max-width: 100px }` filled the whole list.
TEST(ListItemLayoutTest, HonoursMaxWidth) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Body);
    auto ul = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Ul);
    auto li = DomFactory::create_element(arena, Hummingbird::Html::TagNames::Li);
    li->append_child(DomFactory::create_text(arena, "Item"));
    ul->append_child(std::move(li));
    body->append_child(std::move(ul));

    Parser parser("body, ul, li { margin: 0; padding: 0; } li { max-width: 100px; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto render_root = builder.build(body.get());
    ASSERT_NE(render_root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 400, 200});

    const auto& ul_box = render_root->get_children()[0];
    auto* list_item = dynamic_cast<RenderListItem*>(ul_box->get_children()[0].get());
    ASSERT_NE(list_item, nullptr);
    EXPECT_FLOAT_EQ(list_item->get_rect().width, 100.0f) << "the list item ignored its max-width";
}
