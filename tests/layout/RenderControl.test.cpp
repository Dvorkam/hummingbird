#include <gtest/gtest.h>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "layout/controls/RenderBreak.h"
#include "layout/controls/RenderRule.h"
#include "style/types/ComputedStyle.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;

TEST(RenderBreakLayoutTest, UsesDefaultLineHeightWhenUnset) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto br = DomFactory::create_element(arena, "br");
    auto render_break = RenderBreak::create(br.get());

    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 100, 0};
    render_break->layout(context, bounds);

    EXPECT_FLOAT_EQ(render_break->get_rect().height, 16.0f);
    EXPECT_FLOAT_EQ(render_break->get_rect().width, 0.0f);
}

TEST(RenderRuleLayoutTest, UsesDefaultHeightWhenUnset) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto hr = DomFactory::create_element(arena, "hr");
    auto render_rule = RenderRule::create(hr.get());

    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 120, 0};
    render_rule->layout(context, bounds);

    EXPECT_FLOAT_EQ(render_rule->get_rect().height, 2.0f);
    EXPECT_FLOAT_EQ(render_rule->get_rect().width, 120.0f);
}

TEST(RenderRuleLayoutTest, HonorsWidthAndBorderWhenNoHeight) {
    Hummingbird::Core::ArenaAllocator arena(1024);
    auto hr = DomFactory::create_element(arena, "hr");
    auto style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    style->width = Hummingbird::Css::ComputedStyle::LengthValue::from_px(50.0f);
    style->border_style.set_all(Hummingbird::Css::ComputedStyle::BorderStyle::Solid);
    style->border_width = {1.0f, 0.0f, 3.0f, 0.0f};
    hr->set_computed_style(style);

    auto render_rule = RenderRule::create(hr.get());
    Hummingbird::Test::TestGraphicsContext context;
    Rect bounds{0, 0, 120, 0};
    render_rule->layout(context, bounds);

    EXPECT_FLOAT_EQ(render_rule->get_rect().height, 4.0f);
    EXPECT_FLOAT_EQ(render_rule->get_rect().width, 50.0f);
}

// T-CSS-BORDER-STYLE-VALUES-1, consumer sweep.
//
// `<hr>` reads border_style itself, and it asked for `Solid` specifically. So
// once `dashed` finally reached ComputedStyle, an `<hr>` styled with it fell
// past this check to the legacy dark fill and ignored the declared size and
// colour entirely — the parser was fixed and one consumer was not.
//
// The sweep that found the other three consumers grepped for comparisons
// against `None`, which is why this file was missed: it compares against
// `Solid`. Asserting on the RESULT (the box the rule lays out) rather than on
// the predicate is the point — the previous demo test only asked the new
// predicate for its own answer, which cannot catch a consumer that never calls
// it.
namespace {
std::shared_ptr<Hummingbird::Css::ComputedStyle> rule_style_with(
    Hummingbird::Css::ComputedStyle::BorderStyle border_style) {
    auto style = std::make_shared<Hummingbird::Css::ComputedStyle>(Hummingbird::Css::default_computed_style());
    style->width = Hummingbird::Css::ComputedStyle::LengthValue::from_px(50.0f);
    style->border_style.set_all(border_style);
    style->border_width = {1.0f, 0.0f, 3.0f, 0.0f};
    return style;
}
}  // namespace

TEST(RenderRuleLayoutTest, EveryPaintingBorderStyleSizesTheRule) {
    using BorderStyle = Hummingbird::Css::ComputedStyle::BorderStyle;
    // Each of these draws, so each must give the rule its declared 4px height
    // rather than falling back to the 2px default.
    const BorderStyle painting[] = {BorderStyle::Solid,  BorderStyle::Dashed, BorderStyle::Dotted, BorderStyle::Double,
                                    BorderStyle::Groove, BorderStyle::Ridge,  BorderStyle::Inset,  BorderStyle::Outset};
    for (auto border_style : painting) {
        Hummingbird::Core::ArenaAllocator arena(1024);
        auto hr = DomFactory::create_element(arena, "hr");
        hr->set_computed_style(rule_style_with(border_style));
        auto render_rule = RenderRule::create(hr.get());
        Hummingbird::Test::TestGraphicsContext context;
        render_rule->layout(context, Rect{0, 0, 120, 0});

        EXPECT_FLOAT_EQ(render_rule->get_rect().height, 4.0f)
            << "an <hr> with border style " << static_cast<int>(border_style)
            << " ignored its declared border and fell back to the default rule";
    }
}

// The two that draw nothing must NOT take the border path, so the rule keeps
// its default height instead of being sized by a border it will never paint.
TEST(RenderRuleLayoutTest, NonPaintingBorderStylesLeaveTheDefaultRule) {
    using BorderStyle = Hummingbird::Css::ComputedStyle::BorderStyle;
    for (auto border_style : {BorderStyle::None, BorderStyle::Hidden}) {
        Hummingbird::Core::ArenaAllocator arena(1024);
        auto hr = DomFactory::create_element(arena, "hr");
        hr->set_computed_style(rule_style_with(border_style));
        auto render_rule = RenderRule::create(hr.get());
        Hummingbird::Test::TestGraphicsContext context;
        render_rule->layout(context, Rect{0, 0, 120, 0});

        EXPECT_FLOAT_EQ(render_rule->get_rect().height, 2.0f) << "a non-painting border style still sized the rule";
    }
}
