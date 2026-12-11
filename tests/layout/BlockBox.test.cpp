#include "layout/block/BlockBox.h"

#include <gtest/gtest.h>

#include <chrono>
#include <type_traits>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "core/platform_api/IImageDecoder.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagNames.h"
#include "layout/TreeBuilder.h"
#include "layout/controls/RenderRule.h"
#include "layout/flow/InlineBox.h"
#include "layout/flow/TextBox.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/replaced/ObjectFitUtils.h"
#include "layout/replaced/RenderImage.h"
#include "layout/replaced/ReplacedSizingUtils.h"
#include "renderer/Painter.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "style/types/ComputedStyle.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;
namespace Attr = Hummingbird::Html::AttributeNames;
namespace Tag = Hummingbird::Html::TagNames;
using Hummingbird::IGraphicsContext;
using Hummingbird::ImageBitmap;
using Hummingbird::PixelFormat;

namespace {
RenderObject* find_by_id(RenderObject* node, std::string_view id) {
    if (!node) return nullptr;
    if (auto* element = dynamic_cast<const Element*>(node->get_dom_node())) {
        if (const auto* attr = element->find_attribute("id")) {
            if (*attr == id) {
                return node;
            }
        }
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_by_id(child.get(), id)) {
            return found;
        }
    }
    return nullptr;
}
}  // namespace

TEST(BlockBoxLayoutTest, SimpleStacking) {
    // Create a DOM tree: <body><p/><p/></body>
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto dom_root = DomFactory::create_element(arena, "body");
    auto p1 = DomFactory::create_element(arena, "p");
    auto p2 = DomFactory::create_element(arena, "p");
    // Give the paragraphs some fake height for testing layout
    // In a real scenario, this would come from child text nodes or CSS
    p1->set_attribute(Attr::Height, "10");
    p2->set_attribute(Attr::Height, "20");
    dom_root->append_child(std::move(p1));
    dom_root->append_child(std::move(p2));

    // Build the render tree
    TreeBuilder tree_builder;
    auto render_root = tree_builder.build(dom_root.get());

    // Create a dummy layout function for the test that gives a fixed height
    // This is a hack for now. A real implementation would calculate height from children.
    class TestBlockBox : public BlockBox {
    public:
        explicit TestBlockBox(const Node* dom_node) : BlockBox(dom_node) {}
        void layout_impl(IGraphicsContext& context, const LayoutInput& input) override {
            BlockBox::layout_impl(context, input);
            const auto* element_node = dynamic_cast<const Hummingbird::DOM::Element*>(get_dom_node());
            if (element_node) {
                const auto& attributes = element_node->get_attributes();
                auto it = attributes.find(std::string(Attr::Height));
                if (it != attributes.end()) {
                    m_rect.height = std::stof(it->second);
                }
            }
        }
    };

    // This is also a hack. We can't easily swap the type created by the TreeBuilder.
    // For now, we'll manually create the test objects.
    auto test_render_root = std::make_unique<TestBlockBox>(dom_root.get());
    auto test_p1 = std::make_unique<TestBlockBox>(dom_root->get_children()[0].get());
    auto test_p2 = std::make_unique<TestBlockBox>(dom_root->get_children()[1].get());
    test_render_root->append_child(std::move(test_p1));
    test_render_root->append_child(std::move(test_p2));

    // Layout the tree
    Rect viewport = {0, 0, 800, 600};
    Hummingbird::Test::TestGraphicsContext context;
    test_render_root->layout(context, viewport);

    // Assertions
    const auto& children = test_render_root->get_children();
    ASSERT_EQ(children.size(), 2);

    const auto& rect1 = children[0]->get_rect();
    EXPECT_EQ(rect1.x, 0);
    EXPECT_EQ(rect1.y, 0);
    EXPECT_EQ(rect1.width, 800);
    EXPECT_EQ(rect1.height, 10);

    const auto& rect2 = children[1]->get_rect();
    EXPECT_EQ(rect2.x, 0);
    EXPECT_EQ(rect2.y, 10);  // Should be stacked below the first one
    EXPECT_EQ(rect2.width, 800);
    EXPECT_EQ(rect2.height, 20);

    // The root's height should be the sum of the children's heights
    EXPECT_EQ(test_render_root->get_rect().height, 30);
}

TEST(BlockBoxLayoutTest, InlineBlockShrinksToContent) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto span = DomFactory::create_element(arena, "span");
    auto text = DomFactory::create_text(arena, "Hello");
    span->append_child(std::move(text));

    auto inline_block = InlineBlockBox::create(span.get());
    inline_block->append_child(TextBox::create(dynamic_cast<Text*>(span->get_children()[0].get())));

    // Through the entry point every line uses: an atomic inline is
    // shrink-to-fit by being MEASURED (`measure_atomic_inline`). A definite pass
    // handed a width keeps it, as every box does (S084: re-shrinking there
    // closed a wrapped `max-width` inline-block over its first line).
    Hummingbird::Test::TestGraphicsContext context;
    const float available = 300.0f;
    const auto size = InlineLayout::measure_atomic_inline(context, *inline_block, available);

    EXPECT_LT(size.width, available);
    EXPECT_GT(size.width, 0.0f);
    EXPECT_FLOAT_EQ(inline_block->get_rect().width, size.width);
}

TEST(BlockBoxLayoutTest, BlockDescendantDoesNotBalloonInlineBlockShrinkToFitWidth) {
    // Regression for T-LAYOUT-SHRINK-TO-FIT-1 (same root cause as
    // T-LAYOUT-TABLE-INTRINSIC-BLOCK-1): measure_inline() lays an inline-block's
    // children out at an oversized probe width. A nested auto-width
    // display:block descendant must not be measured at that stretched width, or
    // the inline-block balloons to ~kInlineAtomicLayoutWidth and shoves any
    // following inline content off-screen.
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto wrapper = DomFactory::create_element(arena, "span");
    wrapper->set_attribute("id", "w");
    auto nested_block = DomFactory::create_element(arena, "div");
    nested_block->append_child(DomFactory::create_text(arena, "x"));
    wrapper->append_child(std::move(nested_block));
    body->append_child(std::move(wrapper));
    body->append_child(DomFactory::create_text(arena, "y"));

    Parser css_parser("body, div, span { margin: 0; padding: 0; } #w { display: inline-block; }");
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    root->layout(context, viewport);

    auto* wrapper_render = find_by_id(root.get(), "w");
    ASSERT_NE(wrapper_render, nullptr);

    // Shrinks to its (short) text content, not the ~100000px measurement probe.
    EXPECT_LT(wrapper_render->get_rect().width, 200.0f)
        << "inline-block ballooned to " << wrapper_render->get_rect().width;
}

// Regression for T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1, reported live from
// novinky.cz:
//   <span class='c_bq' rect=(598,418.26 100000x24) display=inline-block width=100%
// A box literally 100000px wide. `layout_inline_block` skipped shrink-to-fit
// whenever the STYLE had a width, on the reasoning that an author width is
// authoritative. True for `width: 200px`. For `width: 100%` the percentage is
// indefinite during an intrinsic pass, so it never resolved, the box fell back to
// "fill available", and available was the measurement probe.
//
// The sibling test above covers a nested BLOCK ballooning the probe; this covers
// the inline-block's OWN percentage width, which is a different path and was the
// one that shipped.
TEST(BlockBoxLayoutTest, PercentWidthInlineBlockDoesNotAdoptTheMeasurementProbe) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto body = DomFactory::create_element(arena, "body");
    auto wrapper = DomFactory::create_element(arena, "span");
    wrapper->set_attribute("id", "w");
    wrapper->append_child(DomFactory::create_text(arena, "hi"));
    body->append_child(std::move(wrapper));

    Parser css_parser("body, span { margin: 0; padding: 0; } #w { display: inline-block; width: 100%; }");
    auto sheet = css_parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());

    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    Rect viewport{0, 0, 800, 600};
    root->layout(context, viewport);

    auto* wrapper_render = find_by_id(root.get(), "w");
    ASSERT_NE(wrapper_render, nullptr);
    EXPECT_LE(wrapper_render->get_rect().width, viewport.width)
        << "inline-block took the probe width: " << wrapper_render->get_rect().width;
}

TEST(BlockBoxLayoutTest, FloatLeftShiftsInlineContent) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, "div");
    auto hr = DomFactory::create_element(arena, "hr");
    auto text = DomFactory::create_text(arena, "Hello world");
    root->append_child(std::move(hr));
    root->append_child(std::move(text));

    auto root_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    root->set_computed_style(root_style);

    auto float_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    float_style->float_type = Hummingbird::Css::ComputedStyle::Float::Left;
    float_style->width = Hummingbird::Css::ComputedStyle::LengthValue::from_px(50.0f);
    float_style->height = Hummingbird::Css::ComputedStyle::LengthValue::from_px(10.0f);
    root->get_children()[0]->set_computed_style(float_style);

    auto render_root = BlockBox::create(root.get());
    auto render_rule = RenderRule::create(root->get_children()[0].get());
    auto render_text = TextBox::create(dynamic_cast<Text*>(root->get_children()[1].get()));
    render_root->append_child(std::move(render_rule));
    render_root->append_child(std::move(render_text));

    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 200, 0};
    render_root->layout(context, bounds);

    const auto& text_rect = render_root->get_children()[1]->get_rect();
    EXPECT_GE(text_rect.x, 50.0f);
}

TEST(BlockBoxLayoutTest, BlockStaysBesideFloatWhenRoom) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, "div");
    auto img = DomFactory::create_element(arena, "img");
    auto hr = DomFactory::create_element(arena, "hr");
    img->set_attribute(Attr::Width, "88");
    img->set_attribute(Attr::Height, "31");
    root->append_child(std::move(img));
    root->append_child(std::move(hr));

    auto root_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    root->set_computed_style(root_style);

    auto img_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    img_style->float_type = Hummingbird::Css::ComputedStyle::Float::Right;
    img_style->width = Hummingbird::Css::ComputedStyle::LengthValue::from_px(88.0f);
    img_style->height = Hummingbird::Css::ComputedStyle::LengthValue::from_px(31.0f);
    root->get_children()[0]->set_computed_style(img_style);

    auto render_root = BlockBox::create(root.get());
    auto render_img = RenderImage::create(dynamic_cast<Element*>(root->get_children()[0].get()));
    auto render_rule = RenderRule::create(root->get_children()[1].get());
    render_root->append_child(std::move(render_img));
    render_root->append_child(std::move(render_rule));

    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 200, 0};
    render_root->layout(context, bounds);

    const auto& rule_rect = render_root->get_children()[1]->get_rect();
    EXPECT_FLOAT_EQ(rule_rect.x, 0.0f);
    EXPECT_FLOAT_EQ(rule_rect.y, 0.0f);
    EXPECT_FLOAT_EQ(rule_rect.width, 112.0f);
}

TEST(BlockBoxLayoutTest, FloatImageInsideLinkIsFloated) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, "div");
    auto link = DomFactory::create_element(arena, "a");
    auto img = DomFactory::create_element(arena, "img");
    img->set_attribute(Attr::Width, "88");
    img->set_attribute(Attr::Height, "31");
    link->append_child(std::move(img));
    root->append_child(std::move(link));
    root->append_child(DomFactory::create_text(arena, "Trailing text"));

    auto root_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    root->set_computed_style(root_style);

    auto link_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    link_style->display = Hummingbird::Css::ComputedStyle::Display::Inline;
    root->get_children()[0]->set_computed_style(link_style);

    auto img_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    img_style->display = Hummingbird::Css::ComputedStyle::Display::Inline;
    img_style->float_type = Hummingbird::Css::ComputedStyle::Float::Right;
    img_style->width = Hummingbird::Css::ComputedStyle::LengthValue::from_px(88.0f);
    img_style->height = Hummingbird::Css::ComputedStyle::LengthValue::from_px(31.0f);
    root->get_children()[0]->get_children()[0]->set_computed_style(img_style);

    auto render_root = BlockBox::create(root.get());
    auto render_link = InlineBox::create(dynamic_cast<Element*>(root->get_children()[0].get()));
    auto render_img = RenderImage::create(dynamic_cast<Element*>(root->get_children()[0]->get_children()[0].get()));
    render_link->append_child(std::move(render_img));
    render_root->append_child(std::move(render_link));
    render_root->append_child(TextBox::create(dynamic_cast<Text*>(root->get_children()[1].get())));

    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 200, 0};
    render_root->layout(context, bounds);

    const auto& link_rect = render_root->get_children()[0]->get_rect();
    EXPECT_FLOAT_EQ(link_rect.width, 88.0f);
    EXPECT_FLOAT_EQ(link_rect.x, 112.0f);
}

// --- Story 8.5.1: percentage sizing for replaced elements -------------------

TEST(ReplacedSizingTest, PercentWidthResolvesAgainstContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(50.0f);
    ReplacedSizing::IntrinsicSize intrinsic;  // no intrinsic size

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/200.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 100.0f);  // 50% of the 200px containing block
}

TEST(ReplacedSizingTest, PercentHeightResolvesAgainstContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.height = ComputedStyle::LengthValue::from_percent(25.0f);
    ReplacedSizing::IntrinsicSize intrinsic;

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/200.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.height, 100.0f);  // 25% of the 400px containing block
}

TEST(ReplacedSizingTest, IndefinitePercentHeightBehavesAsAuto) {
    // Seznam's picture component applies width:100%; height:100% to each image,
    // while its wrapper has auto height. The unresolved vertical percentage is
    // auto, so the resolved width and intrinsic ratio determine the height; it
    // must not become a literal 100px.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);
    style.height = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{320.0f, 180.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/220.0f, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.width, 220.0f);
    EXPECT_FLOAT_EQ(size.height, 123.75f);
}

TEST(ReplacedSizingTest, CssAutoHeightOverridesHtmlPresentationalHint) {
    // Responsive images commonly expose their natural dimensions as HTML
    // attributes, then use CSS width:100%; height:auto. Style computation has
    // already allowed CSS to override the low-priority height hint, so layout
    // must not re-read and resurrect the raw 2304px attribute.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "4096");
    img->set_attribute(Attr::Height, "2304");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{1200.0f, 675.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/194.0f, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.width, 194.0f);
    EXPECT_FLOAT_EQ(size.height, 109.125f);
}

TEST(ReplacedSizingTest, UnstyledImageStillUsesHtmlDimensions) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "88");
    img->set_attribute(Attr::Height, "31");
    ReplacedSizing::IntrinsicSize intrinsic;

    auto size = ReplacedSizing::compute_layout_size(*img, nullptr, 300.0f, 150.0f, intrinsic);
    EXPECT_FLOAT_EQ(size.width, 88.0f);
    EXPECT_FLOAT_EQ(size.height, 31.0f);
}

TEST(ReplacedSizingTest, PixelWidthIsUnaffectedByContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_px(120.0f);
    ReplacedSizing::IntrinsicSize intrinsic;

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/200.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 120.0f);  // absolute length, no percentage
}

// --- T-LAYOUT-REPLACED-MINMAX-1: §10.4 ordering, and percentages with no basis

TEST(ReplacedSizingTest, MinWidthWinsOverMaxWidthWhenTheyConflict) {
    // CSS 2.1 §10.4 fixes the ORDER: max-width clamps the tentative width, then
    // min-width clamps that result — so min wins a conflict. The replaced path
    // applied them the other way round and returned 100, the same defect
    // T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1 fixed in compute_box_metrics and did not
    // reach here.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_px(150.0f);
    style.min_width = ComputedStyle::LengthValue::from_px(200.0f);
    style.max_width = ComputedStyle::LengthValue::from_px(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic;

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/400.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 200.0f);
}

TEST(ReplacedSizingTest, MinHeightWinsOverMaxHeightWhenTheyConflict) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    ComputedStyle style = default_computed_style();
    style.height = ComputedStyle::LengthValue::from_px(150.0f);
    style.min_height = ComputedStyle::LengthValue::from_px(200.0f);
    style.max_height = ComputedStyle::LengthValue::from_px(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic;

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/400.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.height, 200.0f);
}

TEST(ReplacedSizingTest, PercentMaxWidthWithNoBasisIsIgnoredRatherThanTakenAsPixels) {
    // `img { max-width: 100% }` is the single most common declaration on the web.
    // With no containing block to resolve against, the bare magnitude made it
    // `max-width: 100px` and clamped a 1024px image to a hundredth of a screen.
    // A percentage against an indefinite basis is indefinite: it behaves as
    // `none`. Same shape as T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1, third sighting.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    ComputedStyle style = default_computed_style();
    style.max_width = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{1024.0f, 512.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/std::nullopt, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.width, 1024.0f);
    EXPECT_FLOAT_EQ(size.height, 512.0f);

    // The definite half is asserted too, so a change that simply stopped
    // honouring percentage max-width cannot pass.
    auto definite = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                        /*cb_width=*/300.0f, /*cb_height=*/300.0f);
    EXPECT_FLOAT_EQ(definite.width, 300.0f);
    EXPECT_FLOAT_EQ(definite.height, 150.0f);
}

TEST(ReplacedSizingTest, PercentMinWidthWithNoBasisIsIgnoredRatherThanTakenAsPixels) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    ComputedStyle style = default_computed_style();
    style.min_width = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{40.0f, 20.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/std::nullopt, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.width, 40.0f);  // not stretched to a bare 100px
}

TEST(ReplacedSizingTest, PercentMaxHeightWithNoBasisIsIgnoredRatherThanTakenAsPixels) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    ComputedStyle style = default_computed_style();
    style.max_height = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{1024.0f, 512.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/std::nullopt, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.height, 512.0f);
}

TEST(ReplacedSizingTest, PercentWidthFallsBackToMagnitudeWithoutBasis) {
    // A percentage WIDTH with no basis keeps the pre-8.5.1 bare-magnitude
    // behavior rather than resolving to 0 or crashing. This used to be the
    // inline path's normal case; it is now only reachable from an intrinsic
    // measurement, because `measure_inline` carries a containing block.
    //
    // Deliberately NOT changed to "behaves as auto" alongside the min/max fix:
    // the right answer for a percentage width during a min-content pass is 0 and
    // during a max-content pass is the intrinsic width, and picking one of those
    // is a sizing change on live pages rather than a defect fix
    // (T-LAYOUT-REPLACED-PERCENT-WIDTH-INDEFINITE-1). Min and max are different
    // — an inapplicable constraint has one unambiguous answer, which is to not
    // apply.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(50.0f);
    ReplacedSizing::IntrinsicSize intrinsic;

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/std::nullopt, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.width, 50.0f);  // bare magnitude fallback
}

// This test used to hand `cb_width = 100000` straight to the sizing helper and
// assert it DETECTED the probe by magnitude. Story 10.4.1 moved that invariant:
// callers no longer pass a probe as though it were a containing block, they pass
// no basis at all, so the helper has nothing to detect and the 20000 threshold
// is gone. Rewritten to exercise the contract that actually matters — an
// intrinsic pass must not balloon — through the real layout entry point rather
// than a unit-level stand-in for it.
TEST(ReplacedSizingTest, PercentWidthDoesNotBalloonDuringAnIntrinsicPass) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{256.0f, 256.0f, true, true};

    // No basis: a percentage has nothing to resolve against and falls back to its
    // bare magnitude, which is small and non-ballooning.
    auto measured = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                        /*cb_width=*/std::nullopt, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(measured.width, 100.0f);

    // A real containing block still resolves normally — the point is the
    // DISTINCTION, so asserting only the indefinite half would let a change that
    // broke every percentage pass.
    auto definite = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                        /*cb_width=*/400.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(definite.width, 400.0f);
}

TEST(ReplacedSizingTest, AspectRatioDerivesAutoHeightFromWidth) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_px(44.0f);  // height auto
    ReplacedSizing::IntrinsicSize intrinsic{256.0f, 256.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/400.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 44.0f);
    EXPECT_FLOAT_EQ(size.height, 44.0f);  // 44 / (256/256), not the intrinsic 256
}

TEST(ReplacedSizingTest, AspectRatioDerivesAutoWidthFromHeight) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.height = ComputedStyle::LengthValue::from_px(50.0f);            // width auto
    ReplacedSizing::IntrinsicSize intrinsic{200.0f, 100.0f, true, true};  // ratio 2:1

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/400.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.height, 50.0f);
    EXPECT_FLOAT_EQ(size.width, 100.0f);  // 50 * (200/100)
}

TEST(ReplacedSizingTest, MaxWidthClampFollowsAspectRatio) {
    // The ubiquitous responsive-image pattern: no width/height, max-width:100%.
    // Clamping the width must pull the height along the intrinsic ratio —
    // 1000x500 in a 300px container is 300x150, not 300x500.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.max_width = ComputedStyle::LengthValue::from_percent(100.0f);
    ReplacedSizing::IntrinsicSize intrinsic{1000.0f, 500.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/300.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 300.0f);
    EXPECT_FLOAT_EQ(size.height, 150.0f);
}

TEST(ReplacedSizingTest, ClampedSpecifiedWidthRederivesAutoHeight) {
    // An explicit width that max-width then shrinks: the auto height must follow
    // the clamped width, not the pre-clamp one.
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_px(1000.0f);
    style.max_width = ComputedStyle::LengthValue::from_px(300.0f);
    ReplacedSizing::IntrinsicSize intrinsic{1000.0f, 500.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/2000.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 300.0f);
    EXPECT_FLOAT_EQ(size.height, 150.0f);
}

TEST(ReplacedSizingTest, BothDimensionsSpecifiedIgnoresAspectRatio) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, "img");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_px(88.0f);
    style.height = ComputedStyle::LengthValue::from_px(31.0f);
    ReplacedSizing::IntrinsicSize intrinsic{200.0f, 100.0f, true, true};

    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, intrinsic,
                                                    /*cb_width=*/400.0f, /*cb_height=*/400.0f);
    EXPECT_FLOAT_EQ(size.width, 88.0f);
    EXPECT_FLOAT_EQ(size.height, 31.0f);  // ratio not applied when both are set
}

// --- T-LAYOUT-IMAGE-RESERVES-SPACE-1 ---------------------------------------
//
// `<img width="4096" height="2304" style="width:100%">` is the responsive
// pattern essentially every modern page uses: the attributes carry the RATIO,
// the CSS carries the FIT. Before the pixels arrive this engine had no
// intrinsic size, `height: auto` had nothing to derive from, and sizing fell
// back to the 150px placeholder — so the box grew from 800x150 to 800x450 the
// moment the image decoded, shoving everything below it down by 300px.
//
// The fix is the one every browser adopted in 2019: the width and height
// CONTENT ATTRIBUTES supply a DEFAULT aspect ratio, used until the real one is
// known.

TEST(ReplacedSizingTest, AnImageReservesItsSpaceBeforeItDecodes) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "4096");
    img->set_attribute(Attr::Height, "2304");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);

    ReplacedSizing::IntrinsicSize undecoded;
    auto before = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, undecoded,
                                                      /*cb_width=*/800.0f, /*cb_height=*/std::nullopt);

    ReplacedSizing::IntrinsicSize decoded{4096.0f, 2304.0f, true, true};
    auto after = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, decoded,
                                                     /*cb_width=*/800.0f, /*cb_height=*/std::nullopt);

    // The assertion that matters is the EQUALITY: whatever the box is, arriving
    // pixels must not change it. Asserting only the final size would pass with
    // the shift still there.
    EXPECT_FLOAT_EQ(before.width, after.width);
    EXPECT_FLOAT_EQ(before.height, after.height)
        << "the page moves when the image arrives: " << before.height << "px becomes " << after.height << "px";
    EXPECT_FLOAT_EQ(before.height, 450.0f) << "800 / (4096/2304) is 450";
}

// The attribute stops being a HEIGHT and becomes half of a RATIO. CSS
// `height: auto` still beats it as a length — which is what
// CssAutoHeightOverridesHtmlPresentationalHint is about, and this is the case
// that could quietly undo it: reserving space must not resurrect the 2304px
// attribute as a height.
TEST(ReplacedSizingTest, TheHeightAttributeBecomesARatioNotAHeight) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "4096");
    img->set_attribute(Attr::Height, "2304");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);

    ReplacedSizing::IntrinsicSize undecoded;
    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, undecoded,
                                                    /*cb_width=*/800.0f, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.height, 450.0f);
    EXPECT_NE(size.height, 2304.0f) << "the height attribute was resurrected as a length";
}

// One attribute is not a ratio. Without both there is nothing to reserve, so
// the placeholder stands — guessing from a single number would be inventing a
// shape the page never described.
TEST(ReplacedSizingTest, OneDimensionAttributeAloneReservesNothing) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "4096");
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);

    ReplacedSizing::IntrinsicSize undecoded;
    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, undecoded,
                                                    /*cb_width=*/800.0f, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.height, 150.0f) << "a ratio was invented from a single attribute";
}

// The real pixels win once they arrive. A page whose attributes disagree with
// the image it actually served must end up matching the IMAGE — the attributes
// were only ever a stand-in for a measurement that had not happened yet.
TEST(ReplacedSizingTest, TheDecodedRatioBeatsTheAttributeRatio) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "100");
    img->set_attribute(Attr::Height, "100");  // claims square
    ComputedStyle style = default_computed_style();
    style.width = ComputedStyle::LengthValue::from_percent(100.0f);

    ReplacedSizing::IntrinsicSize decoded{200.0f, 100.0f, true, true};  // is actually 2:1
    auto size = ReplacedSizing::compute_layout_size(*img, &style, 300.0f, 150.0f, decoded,
                                                    /*cb_width=*/800.0f, /*cb_height=*/std::nullopt);
    EXPECT_FLOAT_EQ(size.height, 400.0f) << "the stale attribute ratio outlived the decoded pixels";
}

TEST(BlockBoxLayoutTest, ReplacedPercentWidthResolvesAgainstContainingBlock) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, "div");
    root->append_child(DomFactory::create_element(arena, "img"));

    root->set_computed_style(std::make_shared<ComputedStyle>(default_computed_style()));
    auto img_style = std::make_shared<ComputedStyle>(default_computed_style());
    img_style->display = ComputedStyle::Display::Block;
    img_style->width = ComputedStyle::LengthValue::from_percent(100.0f);
    root->get_children()[0]->set_computed_style(img_style);

    auto render_root = BlockBox::create(root.get());
    render_root->append_child(RenderImage::create(dynamic_cast<Element*>(root->get_children()[0].get())));

    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 200, 0};
    render_root->layout(context, bounds);

    // Before 8.5.1 this resolved to the bare magnitude (100px); now it is 100% of
    // the 200px containing block.
    EXPECT_FLOAT_EQ(render_root->get_children()[0]->get_rect().width, 200.0f);
}

TEST(BlockBoxLayoutTest, ReplacedElementsHonorEmAndRemComputedSizes) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto root = DomFactory::create_element(arena, Tag::Div);
    root->set_attribute(Attr::Id, "root");
    auto em_img = DomFactory::create_element(arena, Tag::Img);
    em_img->set_attribute(Attr::Id, "em");
    auto rem_img = DomFactory::create_element(arena, Tag::Img);
    rem_img->set_attribute(Attr::Id, "rem");
    root->append_child(std::move(em_img));
    root->append_child(std::move(rem_img));

    Parser parser(
        "#root { font-size: 20px; } "
        "img { display: block; font-size: 10px; } "
        "#em { width: 2em; height: 2em; } "
        "#rem { width: 1.5rem; height: 1.5rem; }");
    auto sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, root.get());

    TreeBuilder builder;
    auto render_root = builder.build(root.get());
    Hummingbird::Test::TestGraphicsContext context;
    render_root->layout(context, Rect{0, 0, 200, 0});

    auto* em = find_by_id(render_root.get(), "em");
    auto* rem = find_by_id(render_root.get(), "rem");
    ASSERT_NE(em, nullptr);
    ASSERT_NE(rem, nullptr);
    EXPECT_FLOAT_EQ(em->get_rect().width, 20.0f);
    EXPECT_FLOAT_EQ(em->get_rect().height, 20.0f);
    EXPECT_FLOAT_EQ(rem->get_rect().width, 30.0f);
    EXPECT_FLOAT_EQ(rem->get_rect().height, 30.0f);
}

// --- Story 8.5.2: object-fit placement -------------------------------------

TEST(ObjectFitTest, FillReturnsContentBoxUnchanged) {
    Rect content{0, 0, 200, 100};
    auto r = ObjectFitUtils::compute_fit(ComputedStyle::ObjectFit::Fill, content, 100.0f, 100.0f);
    EXPECT_FALSE(r.needs_clip);
    EXPECT_FLOAT_EQ(r.dest.width, 200.0f);
    EXPECT_FLOAT_EQ(r.dest.height, 100.0f);
}

TEST(ObjectFitTest, ContainPreservesRatioAndCenters) {
    Rect content{0, 0, 200, 100};  // wide box, square image
    auto r = ObjectFitUtils::compute_fit(ComputedStyle::ObjectFit::Contain, content, 100.0f, 100.0f);
    EXPECT_FALSE(r.needs_clip);
    EXPECT_FLOAT_EQ(r.dest.width, 100.0f);  // scaled to fit the 100px height
    EXPECT_FLOAT_EQ(r.dest.height, 100.0f);
    EXPECT_FLOAT_EQ(r.dest.x, 50.0f);  // centered horizontally: (200-100)/2
    EXPECT_FLOAT_EQ(r.dest.y, 0.0f);
}

TEST(ObjectFitTest, CoverFillsBoxAndFlagsClip) {
    Rect content{0, 0, 200, 100};
    auto r = ObjectFitUtils::compute_fit(ComputedStyle::ObjectFit::Cover, content, 100.0f, 100.0f);
    EXPECT_TRUE(r.needs_clip);  // 200x200 exceeds the 100px-tall box
    EXPECT_FLOAT_EQ(r.dest.width, 200.0f);
    EXPECT_FLOAT_EQ(r.dest.height, 200.0f);
    EXPECT_FLOAT_EQ(r.dest.x, 0.0f);
    EXPECT_FLOAT_EQ(r.dest.y, -50.0f);  // centered vertically: (100-200)/2
}

TEST(ObjectFitTest, NoneUsesIntrinsicSize) {
    Rect content{0, 0, 200, 100};
    auto r = ObjectFitUtils::compute_fit(ComputedStyle::ObjectFit::None, content, 100.0f, 100.0f);
    EXPECT_FALSE(r.needs_clip);
    EXPECT_FLOAT_EQ(r.dest.width, 100.0f);
    EXPECT_FLOAT_EQ(r.dest.height, 100.0f);
    EXPECT_FLOAT_EQ(r.dest.x, 50.0f);
}

TEST(ObjectFitTest, ScaleDownNeverScalesUp) {
    // Small box, big image -> behaves like contain (scale down).
    Rect small{0, 0, 50, 50};
    auto down = ObjectFitUtils::compute_fit(ComputedStyle::ObjectFit::ScaleDown, small, 100.0f, 100.0f);
    EXPECT_FLOAT_EQ(down.dest.width, 50.0f);
    EXPECT_FLOAT_EQ(down.dest.height, 50.0f);

    // Big box, small image -> behaves like none (no upscaling).
    Rect big{0, 0, 200, 200};
    auto up = ObjectFitUtils::compute_fit(ComputedStyle::ObjectFit::ScaleDown, big, 100.0f, 100.0f);
    EXPECT_FLOAT_EQ(up.dest.width, 100.0f);
    EXPECT_FLOAT_EQ(up.dest.height, 100.0f);
    EXPECT_FLOAT_EQ(up.dest.x, 50.0f);  // centered in the 200px box
}

// --- Story 8.5.3: overflow:hidden paint-time clip ---------------------------

namespace {
struct OverflowPaint {
    Hummingbird::Test::TestGraphicsContext context;
    Rect root_rect;
};

// Lays out a <div><div></div></div> in a 200-wide box and paints it, returning
// the recording context plus the root's laid-out border box. The caller sets the
// root's overflow (and optionally a uniform border) before calling.
OverflowPaint paint_overflow_fixture(ComputedStyle::Overflow ox, ComputedStyle::Overflow oy, float border = 0.0f) {
    Hummingbird::Core::ArenaAllocator arena(2048);
    auto root = DomFactory::create_element(arena, "div");
    root->append_child(DomFactory::create_element(arena, "div"));

    auto root_style = std::make_shared<ComputedStyle>(default_computed_style());
    root_style->overflow_x = ox;
    root_style->overflow_y = oy;
    root_style->border_width = {border, border, border, border};
    // A real height, because the painter culls boxes that do not intersect the
    // viewport and an auto-height container with an empty child is zero-tall.
    // The old fixture WAS degenerate and nobody noticed: `RenderObject::paint`
    // does no viewport culling, so it clipped a zero-height box quite happily.
    root_style->height = ComputedStyle::LengthValue::from_px(100.0f);
    root->set_computed_style(root_style);
    // The child must OVERFLOW, and must have extent at all. A zero-height child
    // is culled before it can be clipped, so the fixture proved nothing — the
    // third time this fixture has been degenerate in a way that hid the
    // behaviour it names (story 10.3.1 moved the clip onto the clipped boxes
    // themselves, so an empty container now pushes no clip, correctly).
    auto child_style = std::make_shared<ComputedStyle>(default_computed_style());
    child_style->height = ComputedStyle::LengthValue::from_px(300.0f);
    root->get_children()[0]->set_computed_style(child_style);

    auto render_root = BlockBox::create(root.get());
    render_root->append_child(BlockBox::create(dynamic_cast<Element*>(root->get_children()[0].get())));

    OverflowPaint out;
    Rect bounds{0, 0, 200, 100};
    render_root->layout(out.context, bounds);
    out.root_rect = render_root->get_rect();
    // Paint through `Renderer::Painter`, which is what draws the document.
    // These tests used to call `RenderObject::paint` — an entry point the
    // browser never reaches — so they passed for years while `overflow: hidden`
    // clipped nothing on screen (story 10.2.1.2). Testing the path the user
    // gets is the whole point.
    Hummingbird::Renderer::Painter painter;
    Hummingbird::Renderer::PaintOptions options;
    options.viewport = bounds;
    painter.paint(*render_root, out.context, options);
    return out;
}
}  // namespace

TEST(OverflowClipTest, OverflowHiddenClipsChildrenToBorderBox) {
    auto out = paint_overflow_fixture(ComputedStyle::Overflow::Hidden, ComputedStyle::Overflow::Hidden);
    EXPECT_EQ(out.context.push_clip_count, 1);
    EXPECT_EQ(out.context.pop_clip_count, 1);
    ASSERT_EQ(out.context.pushed_clips.size(), 1u);
    // The clip is the root's border box (root painted at offset 0,0).
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].x, out.root_rect.x);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].y, out.root_rect.y);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].width, out.root_rect.width);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].height, out.root_rect.height);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].width, 200.0f);  // fills the container
}

TEST(OverflowClipTest, OverflowVisibleDoesNotClip) {
    auto out = paint_overflow_fixture(ComputedStyle::Overflow::Visible, ComputedStyle::Overflow::Visible);
    EXPECT_EQ(out.context.push_clip_count, 0);
    EXPECT_EQ(out.context.pop_clip_count, 0);
}

TEST(OverflowClipTest, SingleAxisHiddenClipsThatAxisAndLeavesTheOtherFree) {
    // This used to assert the OPPOSITE — that a single-axis `overflow-x: hidden`
    // was left unclipped, because a rectangle cannot express an unbounded y
    // axis. Story 10.2.1.2 resolved that: nothing outside the viewport is
    // visible anyway, so the viewport's extent stands in for infinity on the
    // free axis. A real bound, not a large magic number.
    auto out = paint_overflow_fixture(ComputedStyle::Overflow::Hidden, ComputedStyle::Overflow::Visible);
    ASSERT_EQ(out.context.push_clip_count, 1);
    const auto& clip = out.context.pushed_clips[0];
    EXPECT_FLOAT_EQ(clip.width, out.root_rect.width) << "the hidden axis must be clipped to the box";
    EXPECT_FLOAT_EQ(clip.height, 100.0f) << "the visible axis must be left at the viewport extent";
}

TEST(OverflowClipTest, ClipIsAtThePaddingBoxInsideTheBorder) {
    // With a real border the clip must sit INSIDE it (the padding box), so the
    // border stays visible under overflowing content. A zero-border fixture
    // cannot distinguish this from a border-box clip.
    auto out = paint_overflow_fixture(ComputedStyle::Overflow::Hidden, ComputedStyle::Overflow::Hidden,
                                      /*border=*/2.0f);
    ASSERT_EQ(out.context.pushed_clips.size(), 1u);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].x, out.root_rect.x + 2.0f);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].y, out.root_rect.y + 2.0f);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].width, out.root_rect.width - 4.0f);
    EXPECT_FLOAT_EQ(out.context.pushed_clips[0].height, out.root_rect.height - 4.0f);
}

namespace {
// Builds <div> with a left float (50x40) followed by a block, and returns the
// followed block's y after layout at width 200. The block's clear is set by
// the caller before layout.
struct ClearFixture {
    Hummingbird::Core::ArenaAllocator arena{2048};
    std::shared_ptr<Hummingbird::Css::ComputedStyle> block_style;
    Hummingbird::Core::ArenaPtr<Element> root;
    std::unique_ptr<BlockBox> render_root;

    ClearFixture() {
        root = DomFactory::create_element(arena, "div");
        root->append_child(DomFactory::create_element(arena, "div"));
        root->append_child(DomFactory::create_element(arena, "div"));
        root->set_computed_style(
            std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style()));

        auto float_style =
            std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
        float_style->float_type = Hummingbird::Css::ComputedStyle::Float::Left;
        float_style->width = Hummingbird::Css::ComputedStyle::LengthValue::from_px(50.0f);
        float_style->height = Hummingbird::Css::ComputedStyle::LengthValue::from_px(40.0f);
        root->get_children()[0]->set_computed_style(float_style);

        block_style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
        block_style->height = Hummingbird::Css::ComputedStyle::LengthValue::from_px(10.0f);
        root->get_children()[1]->set_computed_style(block_style);
    }

    float run() {
        render_root = BlockBox::create(root.get());
        render_root->append_child(BlockBox::create(root->get_children()[0].get()));
        render_root->append_child(BlockBox::create(root->get_children()[1].get()));
        Hummingbird::Test::TestGraphicsContext context;
        Rect bounds{0, 0, 200, 0};
        render_root->layout(context, bounds);
        return render_root->get_children()[1]->get_rect().y;
    }
};
}  // namespace

TEST(BlockBoxLayoutTest, ClearLeftDropsBlockBelowLeftFloat) {
    ClearFixture fixture;
    fixture.block_style->clear = Hummingbird::Css::ComputedStyle::Clear::Left;
    EXPECT_GE(fixture.run(), 40.0f);
}

TEST(BlockBoxLayoutTest, ClearBothDropsBlockBelowLeftFloat) {
    ClearFixture fixture;
    fixture.block_style->clear = Hummingbird::Css::ComputedStyle::Clear::Both;
    EXPECT_GE(fixture.run(), 40.0f);
}

TEST(BlockBoxLayoutTest, ClearRightDoesNotClearLeftFloat) {
    // clear:right must ignore a left float, so the block stays beside it.
    ClearFixture fixture;
    fixture.block_style->clear = Hummingbird::Css::ComputedStyle::Clear::Right;
    EXPECT_LT(fixture.run(), 40.0f);
}

TEST(BlockBoxLayoutTest, NoClearLeavesBlockBesideFloat) {
    ClearFixture fixture;  // default clear = None
    EXPECT_LT(fixture.run(), 40.0f);
}

// --- T-LAYOUT-INPUT-STRUCT-1 -------------------------------------------------
// The property that makes adding layout context cheap, pinned so it cannot be
// lost. Story 10.4.1 added ONE parameter to `layout` and touched 30 files, 20 of
// them changing by four lines or fewer — pure signature churn across a 15-way
// virtual. LayoutInput exists so the next field (the viewport for 10.1.1, the
// static position for 10.1.2, a definite block size for 10.4.2) is one line
// here instead.
//
// The implicit conversion is what keeps the ~195 existing call sites readable;
// if someone makes this constructor `explicit`, every one of them breaks and the
// temptation will be to add a parameter to `layout` again instead.
static_assert(std::is_convertible_v<Rect, LayoutInput>,
              "LayoutInput must convert implicitly from Rect, or callers regress to positional context");

TEST(LayoutInputTest, DefaultsToADefiniteLayoutAndCarriesAnExplicitConstraint) {
    const Rect rect{1.0f, 2.0f, 3.0f, 4.0f};

    // The common case: a bare Rect means "lay this out for real".
    const LayoutInput implicit = rect;
    EXPECT_EQ(implicit.constraint, SizeConstraint::Definite);
    EXPECT_FLOAT_EQ(implicit.bounds.width, 3.0f);

    // Measurement says so explicitly rather than being inferred from a
    // suspiciously large width, which was the whole point of 10.4.1.
    const LayoutInput measuring{rect, SizeConstraint::MaxContent};
    EXPECT_TRUE(is_intrinsic_measurement(measuring.constraint));
    EXPECT_FALSE(is_intrinsic_measurement(implicit.constraint));
}

// --- used width: §10.3.3 and §10.4 (T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1) ---------
//
// `compute_box_metrics` is the shared width resolver — see
// doc/dev_guide/width_resolution.md — so these pin the two rules every caller
// inherits from it.
namespace {
struct WidthFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Element> body;
    std::unique_ptr<RenderObject> root;

    void build(const std::string& css) {
        body = DomFactory::create_element(arena, Tag::Body);
        auto parent = DomFactory::create_element(arena, Tag::Div);
        parent->set_attribute("id", "parent");
        auto child = DomFactory::create_element(arena, Tag::Div);
        child->set_attribute("id", "child");
        parent->append_child(std::move(child));
        body->append_child(std::move(parent));

        Parser parser("body, div { margin: 0; padding: 0; } " + css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());
        TreeBuilder builder;
        root = builder.build(body.get());
        ASSERT_NE(root, nullptr);
        root->layout(context, Rect{0, 0, 800, 600});
    }

    float width_of(std::string_view id) {
        auto* node = find_by_id(root.get(), id);
        return node ? node->get_rect().width : -1.0f;
    }
};
}  // namespace

// CSS 2.1 §10.3.3: an explicit width IS the used width. It is not capped by the
// space available — the child overflows, which is one of the ordinary ways a
// page gets a horizontal scrollbar. The resolver used to `std::min` it against
// the parent, silently overriding the author.
TEST(BlockBoxTest, AnExplicitWidthIsNotCappedByItsParent) {
    WidthFixture fixture;
    fixture.build(
        "#parent { width: 100px; }"
        "#child { width: 500px; height: 10px; }");

    EXPECT_FLOAT_EQ(fixture.width_of("parent"), 100.0f);
    EXPECT_FLOAT_EQ(fixture.width_of("child"), 500.0f)
        << "the child was clamped to its parent instead of overflowing it";
}

// §10.4: max-width clamps the tentative width, then min-width clamps THAT. The
// order is the rule, not an implementation detail — min-width wins a conflict,
// which is only true if it is applied last.
TEST(BlockBoxTest, MinWidthBeatsMaxWidthWhenTheyConflict) {
    WidthFixture fixture;
    fixture.build(
        "#parent { width: 800px; }"
        "#child { min-width: 200px; max-width: 100px; height: 10px; }");

    EXPECT_FLOAT_EQ(fixture.width_of("child"), 200.0f) << "max-width overrode min-width; the spec says min-width wins";
}

// The ordinary clamping still works in both directions.
TEST(BlockBoxTest, MaxWidthClampsAnExplicitWidthAndMinWidthRaisesIt) {
    {
        WidthFixture fixture;
        fixture.build(
            "#parent { width: 800px; }"
            "#child { width: 600px; max-width: 300px; height: 10px; }");
        EXPECT_FLOAT_EQ(fixture.width_of("child"), 300.0f);
    }
    {
        WidthFixture fixture;
        fixture.build(
            "#parent { width: 800px; }"
            "#child { width: 50px; min-width: 120px; height: 10px; }");
        EXPECT_FLOAT_EQ(fixture.width_of("child"), 120.0f);
    }
}

// A percentage still resolves against the containing block rather than
// overflowing it — the fix is about explicit lengths, not about percentages.
TEST(BlockBoxTest, APercentageWidthStillFitsItsContainingBlock) {
    WidthFixture fixture;
    fixture.build(
        "#parent { width: 400px; }"
        "#child { width: 50%; height: 10px; }");

    EXPECT_FLOAT_EQ(fixture.width_of("child"), 200.0f);
}

// `box-sizing: border-box` means the declared width INCLUDES padding and
// border, so an explicit width is exact rather than growing by its insets.
TEST(BlockBoxTest, AnExplicitWidthIsExactUnderBorderBoxSizing) {
    WidthFixture fixture;
    fixture.build(
        "#parent { width: 800px; }"
        "#child { width: 300px; padding: 0 20px; box-sizing: border-box; height: 10px; }");

    EXPECT_FLOAT_EQ(fixture.width_of("child"), 300.0f);
}

// An auto-width block starts from the available BORDER-box width, but min/max
// declarations constrain the sizing box selected by box-sizing. Under the
// default content-box model the resolver must remove padding before applying a
// non-binding constraint, then add it back exactly once.
TEST(BlockBoxTest, AutoWidthConstraintsDoNotAddPaddingToTheAvailableWidth) {
    {
        WidthFixture fixture;
        fixture.build(
            "#parent { width: 300px; }"
            "#child { min-width: 100px; padding: 0 20px; height: 10px; }");
        EXPECT_FLOAT_EQ(fixture.width_of("child"), 300.0f) << "a non-binding min-width added the child's padding twice";
    }
    {
        WidthFixture fixture;
        fixture.build(
            "#parent { width: 300px; }"
            "#child { max-width: 400px; padding: 0 20px; height: 10px; }");
        EXPECT_FLOAT_EQ(fixture.width_of("child"), 300.0f) << "a non-binding max-width added the child's padding twice";
    }
    {
        WidthFixture fixture;
        fixture.build(
            "#parent { width: 300px; }"
            "#child { min-width: 280px; padding: 0 20px; height: 10px; }");
        EXPECT_FLOAT_EQ(fixture.width_of("child"), 320.0f)
            << "the binding content-box minimum was not converted to a border box once";
    }
}

// --- T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1 -------------------------------
//
// An atomic inline is measured by laying it out at a ~100000px probe and taking
// the shrink-to-fit result. That result is the box's USED width, so the subtree
// has to be laid out again at it. It was not: `apply_inline_fragment` patched
// only the atomic's own rect, and every descendant kept probe geometry.
//
// The atomic's own width was always right, which is what an inspector or a test
// usually checks — so this reached a user as six `<li>` rects at 99969px on
// old.reddit.com (100000 minus 31px of ancestor insets) rather than as a
// failing assertion.
namespace {
struct AtomicInlineFixture {
    Hummingbird::Core::ArenaAllocator arena{1 << 20, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Element> body;
    std::unique_ptr<RenderObject> root;

    // `markup` is built by the caller so each test states its own shape.
    void layout_with(Hummingbird::Core::ArenaPtr<Element> content, const std::string& css, float viewport = 800.0f) {
        body = DomFactory::create_element(arena, Tag::Body);
        body->append_child(std::move(content));

        Parser parser("body, div, ul, li, span, p { margin: 0; padding: 0; } " + css);
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());
        TreeBuilder builder;
        root = builder.build(body.get());
        ASSERT_NE(root, nullptr);
        root->layout(context, Rect{0, 0, viewport, 600});
    }

    float width_of(std::string_view id) {
        auto* node = find_by_id(root.get(), id);
        return node ? node->get_rect().width : -1.0f;
    }
};
}  // namespace

TEST(BlockBoxTest, AnInlineBlocksDescendantsAreLaidOutAtItsUsedWidth) {
    AtomicInlineFixture fixture;
    auto column = DomFactory::create_element(fixture.arena, Tag::Div);
    column->set_attribute("id", "column");
    auto list = DomFactory::create_element(fixture.arena, Tag::Ul);
    list->set_attribute("id", "list");
    auto item = DomFactory::create_element(fixture.arena, Tag::Li);
    item->set_attribute("id", "item");
    item->append_child(DomFactory::create_text(fixture.arena, "Former"));
    list->append_child(std::move(item));
    column->append_child(std::move(list));
    fixture.layout_with(std::move(column), "#column { display: inline-block; }");

    const float column_width = fixture.width_of("column");
    // The bug was never in the atomic itself, so guard that this stayed right —
    // otherwise the assertions below could pass by everything being huge.
    ASSERT_GT(column_width, 0.0f);
    ASSERT_LT(column_width, 800.0f) << "the inline-block itself failed to shrink to fit";

    EXPECT_LE(fixture.width_of("list"), column_width)
        << "the <ul> kept the ~100000px measurement probe: " << fixture.width_of("list");
    EXPECT_LE(fixture.width_of("item"), column_width)
        << "the <li> kept the ~100000px measurement probe: " << fixture.width_of("item");
}

// Nested atomics: the inner one is measured during the outer one's probe pass,
// so a fix that only re-lays-out the top level leaves the inner subtree stale.
TEST(BlockBoxTest, ANestedInlineBlockAlsoReachesItsDescendants) {
    AtomicInlineFixture fixture;
    auto outer = DomFactory::create_element(fixture.arena, Tag::Div);
    outer->set_attribute("id", "outer");
    auto inner = DomFactory::create_element(fixture.arena, Tag::Div);
    inner->set_attribute("id", "inner");
    auto deep = DomFactory::create_element(fixture.arena, Tag::P);
    deep->set_attribute("id", "deep");
    deep->append_child(DomFactory::create_text(fixture.arena, "x"));
    inner->append_child(std::move(deep));
    outer->append_child(std::move(inner));
    fixture.layout_with(std::move(outer), "#outer, #inner { display: inline-block; }");

    const float outer_width = fixture.width_of("outer");
    ASSERT_GT(outer_width, 0.0f);
    ASSERT_LT(outer_width, 800.0f);
    EXPECT_LE(fixture.width_of("inner"), outer_width);
    EXPECT_LE(fixture.width_of("deep"), outer_width)
        << "the innermost block kept probe geometry: " << fixture.width_of("deep");
}

// The observable, not the rect: a probe-wide descendant makes the document
// claim ~100000px of scrollable width. Asserting here as well as on the rect is
// deliberate — the rect is the cause, but this is what a user would report.
TEST(BlockBoxTest, AnInlineBlockDoesNotGiveTheDocumentAPhantomScrollRange) {
    AtomicInlineFixture fixture;
    auto column = DomFactory::create_element(fixture.arena, Tag::Div);
    column->set_attribute("id", "column");
    auto list = DomFactory::create_element(fixture.arena, Tag::Ul);
    auto item = DomFactory::create_element(fixture.arena, Tag::Li);
    item->append_child(DomFactory::create_text(fixture.arena, "Former"));
    list->append_child(std::move(item));
    column->append_child(std::move(list));
    fixture.layout_with(std::move(column), "#column { display: inline-block; }");

    const Rect overflow = fixture.root->visual_overflow();
    EXPECT_LT(overflow.x + overflow.width, 800.0f)
        << "the document reported " << (overflow.x + overflow.width) << "px of visual overflow";
}

// InlineBox shares the atomic measurement helper, but its layout_impl sizes
// itself from its own content cursor rather than stretching to the bounds — so
// it never carried the probe in the first place. Pinned so that stays true, and
// so the shared helper is not blamed for a defect this path does not have.
TEST(BlockBoxTest, AnInlineWithInsetsDoesNotCarryTheProbe) {
    AtomicInlineFixture fixture;
    auto host = DomFactory::create_element(fixture.arena, Tag::Div);
    host->set_attribute("id", "host");
    auto span = DomFactory::create_element(fixture.arena, Tag::Span);
    span->set_attribute("id", "chip");
    span->append_child(DomFactory::create_text(fixture.arena, "chip"));
    host->append_child(std::move(span));
    fixture.layout_with(std::move(host), "#chip { padding: 4px; }");

    const float chip = fixture.width_of("chip");
    EXPECT_GT(chip, 0.0f);
    EXPECT_LT(chip, 800.0f) << "an inline with insets measured at the probe: " << chip;
}

// Nested inline-blocks must not cost exponentially.
//
// `measure_atomic_inline` lays a box out twice: once at the probe to measure,
// once at the used width so its descendants are not left holding probe
// geometry (T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1). Doing the second pass
// unconditionally means every nested atomic redoes both passes of every atomic
// inside it, and the cost doubles per level — measured at 0.03ms for depth 4
// and 29ms for depth 14, a clean power of two, and it took lemonde.fr's worst
// layout pass from 781ms to 2002ms.
//
// The second pass only matters for a BLOCK-level child, which stretches to
// fill the probe and is therefore stale. An inline-level child sizes to its own
// content, and a nested atomic handles its own subtree.
//
// The bound is deliberately loose: this asserts a SHAPE, not a duration.
// Exponential growth over ten levels is ~1000x, so anything under 50x is
// comfortably linear and immune to a loaded machine.
TEST(BlockBoxTest, NestedInlineBlocksDoNotCostExponentially) {
    const auto time_at_depth = [](int depth) {
        Hummingbird::Core::ArenaAllocator arena{1 << 22, 32};
        Hummingbird::Test::TestGraphicsContext context;
        auto body = DomFactory::create_element(arena, Tag::Body);
        std::vector<Hummingbird::Core::ArenaPtr<Element>> chain;
        for (int i = 0; i < depth; ++i) {
            auto box = DomFactory::create_element(arena, Tag::Div);
            box->set_attribute("class", "ib");
            chain.push_back(std::move(box));
        }
        chain.back()->append_child(DomFactory::create_text(arena, "hello world"));
        for (int i = depth - 1; i > 0; --i) {
            chain[i - 1]->append_child(std::move(chain[i]));
        }
        body->append_child(std::move(chain[0]));

        Parser parser("body, div { margin: 0; padding: 0; } .ib { display: inline-block; }");
        auto sheet = parser.parse();
        StyleEngine engine;
        engine.apply(sheet, body.get());
        TreeBuilder builder;
        auto root = builder.build(body.get());
        const auto start = std::chrono::steady_clock::now();
        root->layout(context, Rect{0, 0, 800, 600});
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };

    const double shallow = time_at_depth(4);
    const double deep = time_at_depth(14);
    // Ten extra levels of nesting, so exponential means ~1024x.
    EXPECT_LT(deep, std::max(shallow, 0.05) * 50.0)
        << "depth 14 took " << deep << "ms against " << shallow << "ms at depth 4 — the per-level doubling is back";
}

// --- T-PERF-RELAYOUT-ON-LOAD-1: is a relayout actually needed? --------------
//
// An arriving image is the TRIGGER for a relayout, not evidence that one is
// needed. Measured over a browsing session, 9 of 21 image-driven whole-document
// relayouts changed no geometry and cost 613ms.
//
// Both directions are tested, and the negative one is the load-bearing half: a
// predicate that always answered "no" would skip every relayout and look
// wonderful on a stopwatch while breaking every page.

TEST(ReplacedResizeTest, AnImageThatMatchesItsReservedSizeNeedsNoRelayout) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "200");
    img->set_attribute(Attr::Height, "100");
    img->set_computed_style(std::make_shared<ComputedStyle>(default_computed_style()));
    auto render = RenderImage::create(img.get());

    ImageBitmap bitmap;
    bitmap.width = 200;
    bitmap.height = 100;
    bitmap.stride = 800;
    bitmap.format = PixelFormat::PRGB32;
    bitmap.pixels.resize(static_cast<size_t>(bitmap.stride) * bitmap.height);
    const Hummingbird::ResourceRef ref{1, 1};
    render->set_image(ref);

    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Test::StubImageResolver resolver(ref, &bitmap);
    context.set_resource_resolver(&resolver);

    // Lay out WITH the pixels available, which is what the second and later
    // passes of a page load do.
    render->layout(context, Rect{0, 0, 400, 300});
    EXPECT_FALSE(render->intrinsic_size_changed(context))
        << "the image was laid out at exactly this intrinsic size; nothing can have moved";
}

TEST(ReplacedResizeTest, AnImageWhosePixelsJustArrivedNeedsARelayout) {
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_computed_style(std::make_shared<ComputedStyle>(default_computed_style()));
    auto render = RenderImage::create(img.get());

    Hummingbird::Test::TestGraphicsContext context;

    // Laid out with NO pixels: the box is the placeholder default.
    render->layout(context, Rect{0, 0, 400, 300});

    ImageBitmap bitmap;
    bitmap.width = 640;
    bitmap.height = 480;
    bitmap.stride = 2560;
    bitmap.format = PixelFormat::PRGB32;
    bitmap.pixels.resize(static_cast<size_t>(bitmap.stride) * 4);
    const Hummingbird::ResourceRef ref{1, 1};
    render->set_image(ref);
    Hummingbird::Test::StubImageResolver resolver(ref, &bitmap);
    context.set_resource_resolver(&resolver);

    EXPECT_TRUE(render->intrinsic_size_changed(context))
        << "pixels arrived where there were none — the box was sized from a default and must be resized";
}

TEST(ReplacedResizeTest, AnImageThatDecodesToADifferentSizeNeedsARelayout) {
    // The attributes promised one shape and the served file is another. The
    // reserved box is wrong and has to be redone — this is the case that makes
    // the check conservative rather than an optimisation that trusts the page.
    Hummingbird::Core::ArenaAllocator arena(4096);
    auto img = DomFactory::create_element(arena, Tag::Img);
    img->set_attribute(Attr::Width, "200");
    img->set_attribute(Attr::Height, "100");
    img->set_computed_style(std::make_shared<ComputedStyle>(default_computed_style()));
    auto render = RenderImage::create(img.get());

    ImageBitmap first;
    first.width = 200;
    first.height = 100;
    first.stride = 800;
    first.format = PixelFormat::PRGB32;
    first.pixels.resize(static_cast<size_t>(first.stride) * first.height);
    const Hummingbird::ResourceRef ref{1, 1};
    render->set_image(ref);

    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Test::StubImageResolver resolver(ref, &first);
    context.set_resource_resolver(&resolver);
    render->layout(context, Rect{0, 0, 400, 300});
    ASSERT_FALSE(render->intrinsic_size_changed(context));

    ImageBitmap replaced;
    replaced.width = 900;
    replaced.height = 300;
    replaced.stride = 3600;
    replaced.format = PixelFormat::PRGB32;
    replaced.pixels.resize(static_cast<size_t>(replaced.stride) * 4);
    Hummingbird::Test::StubImageResolver swapped(ref, &replaced);
    context.set_resource_resolver(&swapped);

    EXPECT_TRUE(render->intrinsic_size_changed(context))
        << "the decoded image is a different shape than the box was sized for";
}

// --- shrink-to-fit honours min-width and max-width ---------------------------
//
// CSS 2.1 10.3.9 computes a shrink-to-fit width as the TENTATIVE width, and
// 10.4 then clamps it like any other: max-width first, min-width last. The
// shrink used to be applied after the clamp, as a bare `min(rect, content)`, so
// a `min-width: 100px` badge reading "hi" came out 16px wide.
TEST(BlockBoxTest, AShrinkToFitInlineBlockHonoursItsOwnMinWidth) {
    AtomicInlineFixture fixture;
    auto badge = DomFactory::create_element(fixture.arena, Tag::Span);
    badge->set_attribute("id", "badge");
    badge->append_child(DomFactory::create_text(fixture.arena, "hi"));
    fixture.layout_with(std::move(badge), "#badge { display: inline-block; min-width: 100px; }");
    EXPECT_FLOAT_EQ(fixture.width_of("badge"), 100.0f) << "the shrink-to-fit width undercut the box's own min-width";
}

TEST(BlockBoxTest, AShrinkToFitInlineBlocksMinWidthIsInItsBoxSizingUnits) {
    AtomicInlineFixture fixture;
    auto badge = DomFactory::create_element(fixture.arena, Tag::Span);
    badge->set_attribute("id", "badge");
    badge->append_child(DomFactory::create_text(fixture.arena, "hi"));
    fixture.layout_with(std::move(badge), "#badge { display: inline-block; min-width: 100px; padding: 0 10px; }");
    EXPECT_FLOAT_EQ(fixture.width_of("badge"), 120.0f) << "a content-box min-width plus 20px of padding";
}

// The same clamp, one level down: a block child's max-content CONTRIBUTION to a
// shrink-to-fit parent is its content clamped by its own min/max-width (CSS
// Sizing 3 5.1). The measurement read only the content, so the parent wrapped a
// child that was then laid out wider -- or narrower -- than the room it got.
TEST(BlockBoxTest, AChildsMinWidthCountsTowardsItsShrinkToFitParent) {
    AtomicInlineFixture fixture;
    auto wrapper = DomFactory::create_element(fixture.arena, Tag::Span);
    wrapper->set_attribute("id", "wrapper");
    auto kid = DomFactory::create_element(fixture.arena, Tag::Div);
    kid->set_attribute("id", "kid");
    kid->append_child(DomFactory::create_text(fixture.arena, "hi"));
    wrapper->append_child(std::move(kid));
    fixture.layout_with(std::move(wrapper), "#wrapper { display: inline-block; } #kid { min-width: 300px; }");
    EXPECT_FLOAT_EQ(fixture.width_of("kid"), 300.0f);
    EXPECT_FLOAT_EQ(fixture.width_of("wrapper"), 300.0f) << "the parent shrank around the child's text, not its box";
}

// The child's content here is one unbreakable 192px word, so it overflows its
// own 100px box -- and the parent wraps the BOX, not the overflow.
//
// Narrowed on purpose: with WRAPPABLE text the parent still comes out narrower
// than 100px, because the measuring pass lays the child out at its max-width and
// reads back the already-wrapped lines rather than the unwrapped max-content.
// A clamp cannot repair a measurement that was taken too narrow; that half is
// filed separately (review pass 1, T-LAYOUT-MAX-WIDTH-WRAPS-MAX-CONTENT-1).
TEST(BlockBoxTest, AChildsMaxWidthCapsItsContributionToItsShrinkToFitParent) {
    AtomicInlineFixture fixture;
    auto wrapper = DomFactory::create_element(fixture.arena, Tag::Span);
    wrapper->set_attribute("id", "wrapper");
    auto kid = DomFactory::create_element(fixture.arena, Tag::Div);
    kid->set_attribute("id", "kid");
    kid->append_child(DomFactory::create_text(fixture.arena, "aaaaaaaaaaaaaaaaaaaaaaaa"));
    wrapper->append_child(std::move(kid));
    fixture.layout_with(std::move(wrapper), "#wrapper { display: inline-block; } #kid { max-width: 100px; }");
    EXPECT_FLOAT_EQ(fixture.width_of("kid"), 100.0f);
    EXPECT_FLOAT_EQ(fixture.width_of("wrapper"), 100.0f)
        << "the parent took the child's overflowing 192px word instead of the child's 100px box";
}

// A PERCENTAGE min/max on the child cannot clamp its contribution: during the
// measurement there is no containing block for it to be a percentage of (CSS
// Sizing 3 5.2.1 treats it as `auto`/`none`), and resolving it anyway against
// the ~100000px probe is the balloon this engine has met nine times.
TEST(BlockBoxTest, AChildsPercentMinWidthDoesNotInflateItsShrinkToFitParent) {
    AtomicInlineFixture fixture;
    auto wrapper = DomFactory::create_element(fixture.arena, Tag::Span);
    wrapper->set_attribute("id", "wrapper");
    auto kid = DomFactory::create_element(fixture.arena, Tag::Div);
    kid->set_attribute("id", "kid");
    kid->append_child(DomFactory::create_text(fixture.arena, "hi"));
    wrapper->append_child(std::move(kid));
    fixture.layout_with(std::move(wrapper), "#wrapper { display: inline-block; } #kid { min-width: 50%; }");
    EXPECT_LT(fixture.width_of("wrapper"), 800.0f) << "a percentage min-width resolved against the measurement probe";
}
