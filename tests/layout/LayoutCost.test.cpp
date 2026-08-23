#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomFactory.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

using namespace Hummingbird::Layout;
using namespace Hummingbird::DOM;
using namespace Hummingbird::Css;

namespace {

size_t count_boxes(const RenderObject& box) {
    size_t total = 1;
    for (const auto& child : box.get_children()) {
        if (child) total += count_boxes(*child);
    }
    return total;
}

struct Cost {
    uint64_t calls = 0;
    size_t boxes = 0;
    double per_box() const { return boxes ? static_cast<double>(calls) / boxes : 0.0; }
};

// One inline-block per level, each holding a block child - the shape of every
// card, nav item and badge on a real page.
Hummingbird::Core::ArenaPtr<Element> nested_inline_blocks(Hummingbird::Core::ArenaAllocator& arena, int depth) {
    auto innermost = DomFactory::create_element(arena, "div");
    innermost->set_attribute("class", "blk");
    innermost->append_child(DomFactory::create_text(arena, "leaf"));
    Hummingbird::Core::ArenaPtr<Element> current = std::move(innermost);
    for (int i = 0; i < depth; ++i) {
        auto span = DomFactory::create_element(arena, "span");
        span->set_attribute("class", "ib");
        auto block = DomFactory::create_element(arena, "div");
        block->set_attribute("class", "blk");
        block->append_child(std::move(current));
        span->append_child(std::move(block));
        current = std::move(span);
    }
    return current;
}

Cost measure_page(Node* body, const std::string& css) {
    Parser parser(css);
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body);
    TreeBuilder builder;
    auto root = builder.build(body);
    if (!root) return {};

    Hummingbird::Test::TestGraphicsContext context;
    RenderObject::reset_layout_call_count();
    root->layout(context, Rect{0, 0, 400, 300});
    return {RenderObject::layout_call_count(), count_boxes(*root)};
}

// One flex container per level, each holding a block item. Flex measures an
// item to find its flex basis and lays it out again at the size it resolved,
// which is the same probe-then-relayout shape as an atomic inline.
Hummingbird::Core::ArenaPtr<Element> nested_flex(Hummingbird::Core::ArenaAllocator& arena, int depth) {
    auto innermost = DomFactory::create_element(arena, "div");
    innermost->set_attribute("class", "blk");
    innermost->append_child(DomFactory::create_text(arena, "leaf"));
    Hummingbird::Core::ArenaPtr<Element> current = std::move(innermost);
    for (int i = 0; i < depth; ++i) {
        auto flex = DomFactory::create_element(arena, "div");
        flex->set_attribute("class", "fx");
        auto block = DomFactory::create_element(arena, "div");
        block->set_attribute("class", "blk");
        block->append_child(std::move(current));
        flex->append_child(std::move(block));
        current = std::move(flex);
    }
    return current;
}

Cost measure_flex_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_flex(arena, depth));
    return measure_page(body.get(),
                        "body, div { margin: 0; padding: 0; } .fx { display: flex; } .blk { display: block; }");
}

Cost measure_flex_column_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_flex(arena, depth));
    return measure_page(body.get(),
                        "body, div { margin: 0; padding: 0; } .fx { display: flex; flex-direction: column; } .blk { "
                        "display: block; }");
}

Hummingbird::Core::ArenaPtr<Element> nested_grids(Hummingbird::Core::ArenaAllocator& arena, int depth) {
    auto innermost = DomFactory::create_element(arena, "div");
    innermost->set_attribute("class", "blk");
    innermost->append_child(DomFactory::create_text(arena, "leaf"));
    Hummingbird::Core::ArenaPtr<Element> current = std::move(innermost);
    for (int i = 0; i < depth; ++i) {
        auto grid = DomFactory::create_element(arena, "div");
        grid->set_attribute("class", "gr");
        auto block = DomFactory::create_element(arena, "div");
        block->set_attribute("class", "blk");
        block->append_child(std::move(current));
        grid->append_child(std::move(block));
        current = std::move(grid);
    }
    return current;
}

Cost measure_grid_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_grids(arena, depth));
    return measure_page(body.get(),
                        "body, div { margin: 0; padding: 0; } .gr { display: grid; } .blk { display: block; }");
}

Cost measure_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_inline_blocks(arena, depth));
    return measure_page(body.get(),
                        "body, div, span { margin: 0; padding: 0; } .ib { display: inline-block; } .blk { display: "
                        "block; }");
}

}  // namespace

// The property is "bounded by a constant", never a specific number. A box may
// legitimately be laid out more than once - shrink-to-fit measures at a probe
// and lays out again at the width it chose - but the multiple must not be a
// function of DEPTH, because that is an exponent.
//
// lemonde.fr measured 4954 boxes / 87025 layout calls / 17.6 per box / 1748ms
// against a comparable page's 6018 boxes / 3429 calls / 0.57 per box / 41ms:
// fewer boxes, 25x the calls, 42x the time. The per-box counter with ancestry
// showed why - 8 -> 16 -> 16 -> 32 -> 96 -> 192 -> 384 outward along one chain,
// each nesting level roughly doubling the level below it, and 2^7 is the 17.6.
TEST(LayoutCostTest, NestedInlineBlocksDoNotMultiplyWithDepth) {
    const Cost shallow = measure_nesting(3);
    const Cost deep = measure_nesting(9);

    ASSERT_GT(shallow.boxes, 0u);
    ASSERT_GT(deep.boxes, 0u);

    // Six more levels is ~3x the boxes. If cost per box is bounded, the call
    // count grows with the boxes; if it is exponential, it grows with 2^depth.
    EXPECT_LT(deep.per_box(), shallow.per_box() * 1.5)
        << "cost per box grows with nesting depth: " << shallow.boxes << " boxes / " << shallow.calls << " calls ("
        << shallow.per_box() << " per box) at depth 3, versus " << deep.boxes << " boxes / " << deep.calls << " calls ("
        << deep.per_box() << " per box) at depth 9";
}

// Flex containers measure an item for its flex basis and then lay it out at the
// size they resolved, so nesting them multiplies for exactly the reason nesting
// inline-blocks did. The lemonde chain that exposed this had one 3x step among
// the 2x ones (32 -> 96), which is what a measuring construct with three passes
// looks like from the outside.
TEST(LayoutCostTest, NestedFlexContainersDoNotMultiplyWithDepth) {
    const Cost shallow = measure_flex_nesting(3);
    const Cost deep = measure_flex_nesting(9);

    ASSERT_GT(shallow.boxes, 0u);
    ASSERT_GT(deep.boxes, 0u);

    EXPECT_LT(deep.per_box(), shallow.per_box() * 1.5)
        << "cost per box grows with nesting depth: " << shallow.boxes << " boxes / " << shallow.calls << " calls ("
        << shallow.per_box() << " per box) at depth 3, versus " << deep.boxes << " boxes / " << deep.calls << " calls ("
        << deep.per_box() << " per box) at depth 9";
}

// The negative half. A cache keyed per box for the whole pass is only sound if
// a max-content size cannot change while the pass runs; a cache that answered
// from a PREVIOUS pass would look wonderful here and be wrong the moment a
// stylesheet or an image arrived and the document was laid out again.
//
// So lay the same tree out twice and require the second pass to cost what the
// first did. If the cache leaked across passes the second would be cheaper,
// and every relayout after a resource arrived would reuse sizes measured
// before it existed.
TEST(LayoutCostTest, TheIntrinsicCacheDoesNotSurviveIntoTheNextPass) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_inline_blocks(arena, 6));

    Parser parser("body, div, span { margin: 0; padding: 0; } .ib { display: inline-block; } .blk { display: block; }");
    Stylesheet sheet = parser.parse();
    StyleEngine engine;
    engine.apply(sheet, body.get());
    TreeBuilder builder;
    auto root = builder.build(body.get());
    ASSERT_NE(root, nullptr);

    Hummingbird::Test::TestGraphicsContext context;
    RenderObject::reset_layout_call_count();
    root->layout(context, Rect{0, 0, 400, 300});
    const uint64_t first = RenderObject::layout_call_count();

    RenderObject::reset_layout_call_count();
    root->layout(context, Rect{0, 0, 400, 300});
    const uint64_t second = RenderObject::layout_call_count();

    ASSERT_GT(first, 0u);
    EXPECT_EQ(second, first) << "the second pass cost " << second << " layout calls against the first pass's " << first
                             << "; an intrinsic size measured in one pass was reused in the next";
}

// Grid measured each item to learn its natural height and then laid it out
// again at the SAME width to "keep the final rect authoritative" - an
// unconditional second pass over every item's subtree, and so an unconditional
// doubling per nesting level.
TEST(LayoutCostTest, NestedGridsDoNotMultiplyWithDepth) {
    const Cost shallow = measure_grid_nesting(3);
    const Cost deep = measure_grid_nesting(9);

    ASSERT_GT(shallow.boxes, 0u);
    ASSERT_GT(deep.boxes, 0u);

    EXPECT_LT(deep.per_box(), shallow.per_box() * 1.5)
        << "cost per box grows with nesting depth: " << shallow.boxes << " boxes / " << shallow.calls << " calls ("
        << shallow.per_box() << " per box) at depth 3, versus " << deep.boxes << " boxes / " << deep.calls << " calls ("
        << deep.per_box() << " per box) at depth 9";
}

// A COLUMN flex container, which is a different code path from a row one and
// was the one lemonde.fr is built out of. Its card chain read
// `FlexBox{16} -> BlockBox{32} -> ... -> FlexBox{64} -> BlockBox{129}`: every
// doubling step a flex container laying its item out twice.
//
// This test exists because the row fixture above passed while the real page
// still doubled. `display: flex` defaults to `row`, so the fixture exercised
// the branch that was already bounded and never the branch that was not - a
// test double narrower than the thing it stood for, which is the failure mode
// that certifies bugs rather than catching them.
TEST(LayoutCostTest, NestedColumnFlexContainersDoNotMultiplyWithDepth) {
    const Cost shallow = measure_flex_column_nesting(3);
    const Cost deep = measure_flex_column_nesting(9);

    ASSERT_GT(shallow.boxes, 0u);
    ASSERT_GT(deep.boxes, 0u);

    EXPECT_LT(deep.per_box(), shallow.per_box() * 1.5)
        << "cost per box grows with nesting depth: " << shallow.boxes << " boxes / " << shallow.calls << " calls ("
        << shallow.per_box() << " per box) at depth 3, versus " << deep.boxes << " boxes / " << deep.calls << " calls ("
        << deep.per_box() << " per box) at depth 9";
}
