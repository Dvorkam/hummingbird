#include <gtest/gtest.h>

#include <iostream>
#include <cstddef>
#include <cstdint>
#include <functional>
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
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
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

// The same nesting, but every level OVERFLOWS, so `flex-shrink` bites at each
// one. That is the branch on which an item's automatic minimum size is
// measured, and measuring it lays the item's subtree out again at a wrap width
// — a per-item re-layout inside a construct that is already nested.
Cost measure_shrinking_flex_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_flex(arena, depth));
    // Two items per level, each wider than the 400px viewport can hold, so
    // there is always negative free space to distribute.
    return measure_page(body.get(),
                        "body, div { margin: 0; padding: 0; } .fx { display: flex; width: 300px; } "
                        ".blk { display: block; width: 400px; }");
}

Cost measure_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_inline_blocks(arena, depth));
    return measure_page(body.get(),
                        "body, div, span { margin: 0; padding: 0; } .ib { display: inline-block; } .blk { display: "
                        "block; }");
}

// The same chain with every level a FLOAT with an auto width: each is measured
// for its shrink-to-fit width and laid out again at it (CSS 2.1 §10.3.5).
Cost measure_float_nesting(int depth) {
    Hummingbird::Core::ArenaAllocator arena(65536);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_inline_blocks(arena, depth));
    return measure_page(body.get(),
                        "body, div, span { margin: 0; padding: 0; } .ib { float: left; } .blk { display: block; }");
}

// Nested flex ROWS, each with a taller sibling so every level stretches, and a
// percentage length at the leaf so the stretch retry is armed all the way up.
Hummingbird::Core::ArenaPtr<Element> nested_stretching_rows(Hummingbird::Core::ArenaAllocator& arena, int depth) {
    auto innermost = DomFactory::create_element(arena, "div");
    innermost->set_attribute("class", "leaf");
    innermost->append_child(DomFactory::create_text(arena, "leaf"));
    Hummingbird::Core::ArenaPtr<Element> current = std::move(innermost);
    for (int i = 0; i < depth; ++i) {
        auto flex = DomFactory::create_element(arena, "div");
        flex->set_attribute("class", "fx");
        auto tall = DomFactory::create_element(arena, "div");
        tall->set_attribute("class", "tall");
        // Taller at every level going OUT, so each item is genuinely shorter
        // than its sibling and every level really stretches. Equal heights make
        // `stretched > rect.height` false and no retry runs at all, which is how
        // the first version of this probe measured a flat 2.0 while testing
        // nothing.
        tall->set_attribute("style", "height:" + std::to_string(40 + 10 * (i + 1)) + "px");
        auto item = DomFactory::create_element(arena, "div");
        item->set_attribute("class", "item");
        item->append_child(std::move(current));
        flex->append_child(std::move(tall));
        flex->append_child(std::move(item));
        current = std::move(flex);
    }
    return current;
}

Cost measure_stretching_row_nesting(int depth, const std::string& leaf_css) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_stretching_rows(arena, depth));
    return measure_page(body.get(),
                        "body, div { margin: 0; padding: 0; } .fx { display: flex; } "
                        ".tall { width: 20px; } .item { width: 200px; } .leaf { " +
                            leaf_css + " }");
}

// The same shape as `nested_stretching_rows`, in a grid: two columns, the first
// holding a box tall enough to size the row and the second an item with no
// height of its own, which `align-self: stretch` then grows to the track.
Hummingbird::Core::ArenaPtr<Element> nested_stretching_grids(Hummingbird::Core::ArenaAllocator& arena, int depth) {
    auto innermost = DomFactory::create_element(arena, "div");
    innermost->set_attribute("class", "leaf");
    innermost->append_child(DomFactory::create_text(arena, "leaf"));
    Hummingbird::Core::ArenaPtr<Element> current = std::move(innermost);
    for (int i = 0; i < depth; ++i) {
        auto grid = DomFactory::create_element(arena, "div");
        grid->set_attribute("class", "gr");
        auto tall = DomFactory::create_element(arena, "div");
        tall->set_attribute("class", "tall");
        tall->set_attribute("style", "height:" + std::to_string(40 + 10 * (i + 1)) + "px");
        auto item = DomFactory::create_element(arena, "div");
        item->set_attribute("class", "item");
        item->append_child(std::move(current));
        grid->append_child(std::move(tall));
        grid->append_child(std::move(item));
        current = std::move(grid);
    }
    return current;
}

Cost measure_stretching_grid_nesting(int depth, const std::string& leaf_css) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_stretching_grids(arena, depth));
    return measure_page(body.get(),
                        "body, div { margin: 0; padding: 0; } .gr { display: grid; grid-template-columns: 20px 200px; }"
                        " .item { width: 200px; } .leaf { " +
                            leaf_css + " }");
}

// And in a table: a row is as tall as its tallest cell, and the others are
// stretched to match after their children were laid out.
Hummingbird::Core::ArenaPtr<Element> nested_stretching_tables(Hummingbird::Core::ArenaAllocator& arena, int depth) {
    auto innermost = DomFactory::create_element(arena, "div");
    innermost->set_attribute("class", "leaf");
    innermost->append_child(DomFactory::create_text(arena, "leaf"));
    Hummingbird::Core::ArenaPtr<Element> current = std::move(innermost);
    for (int i = 0; i < depth; ++i) {
        auto table = DomFactory::create_element(arena, "table");
        auto row = DomFactory::create_element(arena, "tr");
        auto tall = DomFactory::create_element(arena, "td");
        tall->set_attribute("class", "tall");
        tall->set_attribute("style", "height:" + std::to_string(40 + 10 * (i + 1)) + "px");
        auto item = DomFactory::create_element(arena, "td");
        item->set_attribute("class", "item");
        item->append_child(std::move(current));
        row->append_child(std::move(tall));
        row->append_child(std::move(item));
        table->append_child(std::move(row));
        current = std::move(table);
    }
    return current;
}

Cost measure_stretching_table_nesting(int depth, const std::string& leaf_css) {
    Hummingbird::Core::ArenaAllocator arena(1 << 20);
    auto body = DomFactory::create_element(arena, "body");
    body->append_child(nested_stretching_tables(arena, depth));
    return measure_page(
        body.get(),
        "body, div, table, tr, td { margin: 0; padding: 0; } .tall { width: 20px; } .leaf { " + leaf_css + " }");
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

// Auto-width floats are fitted the way inline-blocks are (CSS 2.1 §10.3.5):
// measured, then laid out at the width chosen. Nested, that must not become an
// exponent. It is NOT bounded per box either, and the test says so rather than
// asserting what is not true. Inside an ancestor's max-content probe a float is
// fitted too (S084: so that floats side by side are measured side by side),
// which means probing it and then laying its subtree out again at the fitted
// width, and every level below does the same: each level's subtree is laid out
// once per level above it. Measured: 2.6 / 5.7 / 10.2 calls per box at depths
// 3 / 9 / 18, linear per box (quadratic in all), where an exponent would
// multiply by 2^9 between the last two. The same numbers as before S084, when
// the probe filled instead and the re-measure came in the definite pass; the
// quadratic term moved, it did not grow. T-PERF-FLOAT-PROBE-REMEASURE-1.
TEST(LayoutCostTest, NestedAutoWidthFloatsCostNoExponent) {
    const Cost shallow = measure_float_nesting(9);
    const Cost deep = measure_float_nesting(18);

    ASSERT_GT(shallow.boxes, 0u);
    ASSERT_GT(deep.boxes, 0u);
    EXPECT_LT(deep.per_box(), shallow.per_box() * 2.5)
        << shallow.boxes << " boxes / " << shallow.calls << " calls at depth 9, versus " << deep.boxes << " boxes / "
        << deep.calls << " calls at depth 18";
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

// The automatic minimum size (T-LAYOUT-FLEX-AUTO-MIN-SIZE-1) is measured by
// laying an item's subtree out again at a wrap width. That is exactly the
// per-item re-layout this milestone spent itself removing, so it is only asked
// for on a line that is ACTUALLY shrinking — and it has to stay bounded when it
// IS asked for, or crowded pages pay an exponent again.
//
// Nesting is the test because a constant multiple is fine and a multiple per
// LEVEL is not: 2^depth is what took lemonde.fr to 87025 layout calls.
TEST(LayoutCostTest, MeasuringAutomaticMinimumSizeDoesNotMultiplyWithDepth) {
    const Cost shallow = measure_shrinking_flex_nesting(3);
    const Cost deep = measure_shrinking_flex_nesting(9);

    ASSERT_GT(shallow.boxes, 0u);
    ASSERT_GT(deep.boxes, 0u);

    EXPECT_LT(deep.per_box(), shallow.per_box() * 1.5)
        << "cost per box grows with nesting depth once shrinking measures minimums: " << shallow.boxes << " boxes / "
        << shallow.calls << " calls (" << shallow.per_box() << " per box) at depth 3, versus " << deep.boxes
        << " boxes / " << deep.calls << " calls (" << deep.per_box() << " per box) at depth 9";
}

// And the other half: an item whose size comes from its CONTENT is never
// measured for a minimum, however tight or roomy its container is.
//
// The first version of this test asserted something stronger and wrong — that a
// roomy container never measures at all — on the strength of the measurement
// being guarded by negative free space. It is not, and must not be: the
// automatic minimum floors the HYPOTHETICAL main size, so an item with an
// authored `flex-basis: 20px` around a 104px word is 104px wide in a container
// with all the room in the world (CSS Flexbox §4.5). Measuring it there is
// correct, not waste, and the old assertion was pinning a spec violation as if
// it were a performance guarantee.
//
// What survives, and what actually keeps this affordable, is narrower: a basis
// derived from content — `width: auto` with no `flex-basis`, which is nearly
// every item on a real page — is already at least the min-content size, so the
// floor could never raise it and is never asked for. Only a line that is
// genuinely over-full pays.
TEST(LayoutCostTest, ContentSizedItemsAreOnlyMeasuredWhenTheLineIsOverFull) {
    // Identical trees and identical styles; only the container width differs, so
    // the roomy one never shrinks and the tight one always does.
    const char* kAutoWidthItems = "body, div { margin: 0; padding: 0; } .blk { display: block; } .fx ";

    Hummingbird::Core::ArenaAllocator roomy_arena(65536);
    auto roomy_body = DomFactory::create_element(roomy_arena, "body");
    roomy_body->append_child(nested_flex(roomy_arena, 5));
    const Cost roomy =
        measure_page(roomy_body.get(), std::string(kAutoWidthItems) + "{ display: flex; width: 300px; }");

    Hummingbird::Core::ArenaAllocator tight_arena(65536);
    auto tight_body = DomFactory::create_element(tight_arena, "body");
    tight_body->append_child(nested_flex(tight_arena, 5));
    const Cost tight = measure_page(tight_body.get(), std::string(kAutoWidthItems) + "{ display: flex; width: 4px; }");

    ASSERT_EQ(roomy.boxes, tight.boxes) << "the two trees must differ only in whether they overflow";
    EXPECT_LT(roomy.calls, tight.calls)
        << "a roomy row cost " << roomy.calls << " layout calls and an overflowing one " << tight.calls
        << "; if they are equal the minimum is being measured whether or not anything shrinks";
}

// A percentage PADDING is a fraction of a WIDTH, on every side. A definite
// height arriving late cannot change it, so it must not arm the stretch retry --
// and for a while it did, because one subtree flag answered both "does this need
// a real width" and "can a late height change this".
//
// The cost of getting that wrong is not a wasted branch, it is a wasted
// SUBTREE: every level of nesting re-laid out everything below it. Pinned
// against a plain pixel height, which is what "nothing here needs a height"
// looks like -- the two must be indistinguishable.
TEST(LayoutCostTest, AWidthOnlyPercentageDoesNotArmTheHeightRetry) {
    const Cost percent_padding = measure_stretching_row_nesting(12, "padding-left: 10%;");
    const Cost pixel_height = measure_stretching_row_nesting(12, "height: 12px;");

    ASSERT_GT(percent_padding.boxes, 0u);
    EXPECT_EQ(percent_padding.calls, pixel_height.calls)
        << "a percentage padding costs " << percent_padding.calls << " layout calls where a pixel height costs "
        << pixel_height.calls << "; it is arming a height retry it cannot possibly need";
}

// The stretch retries story 10.4.2 introduced re-enter layout on a subtree after
// its parent decides a height. Doing that inside a construct that NESTS is how
// this engine has produced exponential layout twice before, and it did again:
// nested flex rows that stretch at every level, with a percentage height at the
// leaf, measured 25 / 115 / 475 / 1915 / 7675 calls at depths 2 to 10.
//
// A flex container that will re-lay an item out once its line's cross size is
// known now says so before laying it out (`DeferredStretchScope`), and the
// retries underneath defer to that promise instead of each doing their own. The
// growth is polynomial rather than exponential: DOUBLING the depth must not
// multiply the cost by more than a small constant. Quadratic passes at ~3.6x;
// the exponential this replaced would be ~64x.
//
// Not asserted as "bounded per box", unlike the tests above, and that is
// deliberate rather than a weaker standard applied quietly: two passes per
// stretching level is inherent without caching a layout RESULT, so the honest
// property here is the shape of the growth. The residual is filed as
// T-PERF-NESTED-STRETCH-RETRY-1.
TEST(LayoutCostTest, StretchRetriesDoNotMultiplyWithNestingDepth) {
    const Cost shallow = measure_stretching_row_nesting(6, "height: 50%;");
    const Cost deep = measure_stretching_row_nesting(12, "height: 50%;");

    ASSERT_GT(shallow.calls, 0u);
    EXPECT_LT(deep.calls, shallow.calls * 8)
        << "doubling the depth multiplied the cost by " << (static_cast<double>(deep.calls) / shallow.calls)
        << "x: " << shallow.boxes << " boxes / " << shallow.calls << " calls at depth 6, versus " << deep.boxes
        << " boxes / " << deep.calls << " calls at depth 12. A doubling near 64x is the exponent coming back";
}

// The grid's own version of the same exponent, and the reason the promise had
// to be established at every site rather than only where it was first measured.
// A grid item is laid out to learn its natural height, the tracks are sized from
// those heights, and the item is then re-laid out into its area -- so the first
// pass is discarded exactly as a flex line's is, and every retry inside it with
// it. Nested stretching grids measured 37 / 317 / 2557 calls at depths 3, 6 and
// 9 before `DeferredStretchScope` reached `GridBox`.
//
// The bound is the same shape as the flex one: TRIPLING the depth must not
// multiply the cost the way an exponent would. It measures ~6x; the exponential
// it replaced measures ~69x.
TEST(LayoutCostTest, GridStretchRetriesDoNotMultiplyWithNestingDepth) {
    const Cost shallow = measure_stretching_grid_nesting(3, "height: 50%;");
    const Cost deep = measure_stretching_grid_nesting(9, "height: 50%;");

    ASSERT_GT(shallow.calls, 0u);
    EXPECT_LT(deep.calls, shallow.calls * 15)
        << "tripling the depth multiplied the cost by " << (static_cast<double>(deep.calls) / shallow.calls)
        << "x: " << shallow.boxes << " boxes / " << shallow.calls << " calls at depth 3, versus " << deep.boxes
        << " boxes / " << deep.calls << " calls at depth 9";
}

// The table is measured DIFFERENTLY, and deliberately so, because it is the one
// site whose baseline is not flat.
//
// Nested tables are already exponential without any percentage anywhere:
// measured on `milestone/10`, before this branch existed, at 67 / 1822 / 49207
// layout calls for depths 3 / 6 / 9 -- and identically for a percentage leaf and
// a pixel one, because nothing on that branch resolved a percentage height at
// all. That cost belongs to the table column algorithm re-measuring nested
// tables, it is filed as T-PERF-NESTED-TABLE-MEASUREMENT-1, and asserting
// polynomial growth here would be asserting someone else's bug is fixed.
//
// So this pins the part that IS this story's: the stretch retry must not add an
// exponent of its own on top. A percentage leaf costs ~3.9x a pixel leaf at
// depth 9 with the promise in place, and 12.4x without it -- and that ratio
// grows with depth in the second case, which is what "another exponent" looks
// like from the outside.
TEST(LayoutCostTest, TableStretchRetriesAddNoExponentOfTheirOwn) {
    const Cost with_percent = measure_stretching_table_nesting(9, "height: 50%;");
    const Cost without = measure_stretching_table_nesting(9, "height: 12px;");

    ASSERT_GT(without.calls, 0u);
    EXPECT_LT(with_percent.calls, without.calls * 8)
        << "a percentage height multiplied the cost of a nested table by "
        << (static_cast<double>(with_percent.calls) / without.calls) << "x: " << with_percent.calls << " calls against "
        << without.calls
        << " for the same page with a pixel height. The retry is compounding "
           "with the table's own nesting cost instead of riding on top of it";
}

// A table lays each cell's subtree out THREE times -- once for its min-content
// width, once for its max-content width, once for real -- so a table inside a
// cell was laid out three times over, and one inside that nine. The per-box
// chain read 1 -> 3 -> 9 -> 27 straight down the nesting, and nine levels cost
// **49,207 layout calls over 39 boxes** (T-PERF-NESTED-TABLE-MEASUREMENT-1).
//
// Memoizing the two measurements per pass collapses that to 35 / 122 / 263 / 458
// at depths 3, 6, 9 and 12 -- 263 against 49,207 at depth nine. Tripling the
// depth now costs ~7.5x where the exponent cost ~734x.
//
// Growth is polynomial, not bounded per box, and the test says so rather than
// claiming the stronger property its neighbours claim: 35 / 122 / 263 / 458
// calls over 15 / 27 / 39 / 51 boxes is 2.3 rising to 9.0 per box. The three
// passes differ in the WIDTH the subtree is laid out at, so they are genuinely
// different layouts, and removing them needs a layout RESULT cached against the
// inputs that produced it -- incremental layout's central mechanism.
//
// That residue has its own ticket, T-PERF-NESTED-TABLE-INTRINSIC-RESIDUAL-1,
// which is where this assertion gets tightened to the bounded-per-box one its
// neighbours make. NOT T-PERF-NESTED-STRETCH-RETRY-1, which this cited first
// and which is a different call site -- height-stretch retries, measured on a
// flex fixture. The two share a fix and nothing else, and citing one for the
// other is how a residue goes missing.
TEST(LayoutCostTest, NestedTablesDoNotMultiplyWithDepth) {
    const Cost shallow = measure_stretching_table_nesting(3, "height: 12px;");
    const Cost deep = measure_stretching_table_nesting(9, "height: 12px;");

    ASSERT_GT(shallow.calls, 0u);
    EXPECT_LT(deep.calls, shallow.calls * 20)
        << "tripling the depth multiplied the cost by " << (static_cast<double>(deep.calls) / shallow.calls)
        << "x: " << shallow.boxes << " boxes / " << shallow.calls << " calls at depth 3, versus " << deep.boxes
        << " boxes / " << deep.calls << " calls at depth 9. A three-level step near 27x is 3^depth coming back";
}

// The other reason a stretched item is laid out again: it places its own
// children by its height (T-LAYOUT-FLEX-STRETCH-REALIGN-1). Here every item is
// itself a centring row, so every level is stretched by its taller sibling,
// re-centres its content, and holds the next row as an item that is NOT
// stretched -- which is the shape that doubles per level if the redo is done
// without the promise that defers the redos underneath it (reasoned from the
// code: each level's redo lays the next row out from scratch a second time;
// that variant was not measured). Doubling the depth must stay polynomial.
TEST(LayoutCostTest, RealignRetriesDoNotMultiplyWithNestingDepth) {
    const auto measure = [](int depth) {
        Hummingbird::Core::ArenaAllocator arena(1 << 20);
        auto body = DomFactory::create_element(arena, "body");
        body->append_child(nested_stretching_rows(arena, depth));
        return measure_page(body.get(), "body, div { margin: 0; padding: 0; } .fx { display: flex; } "
                                        ".tall { width: 20px; } "
                                        ".item { width: 200px; display: flex; align-items: center; }");
    };
    const Cost shallow = measure(6);
    const Cost deep = measure(12);

    ASSERT_GT(shallow.calls, 0u);
    EXPECT_LT(deep.calls, shallow.calls * 8)
        << "doubling the depth multiplied the cost by " << (static_cast<double>(deep.calls) / shallow.calls)
        << "x: " << shallow.boxes << " boxes / " << shallow.calls << " calls at depth 6, versus " << deep.boxes
        << " boxes / " << deep.calls << " calls at depth 12";
    std::cout << "[realign-cost] depth 6: " << shallow.calls << " calls / " << shallow.boxes << " boxes; depth 12: "
              << deep.calls << " calls / " << deep.boxes << " boxes\n";
}

// Building the render tree decides, for each whitespace-only text node, whether
// the nearest sibling on each side sits on a line. Looking forward for that
// sibling afresh from every whitespace node is quadratic whenever the answer is
// "none": the reviewer's input (fresh-eyes review 2026-12-10, finding 5) is an
// inline followed by N hidden elements with a space before each, and it built
// in 1.4 s at N = 10 000, 6.9 s at 20 000 and 37 s at 40 000, against 1.5 ms
// without the spaces (T-LAYOUT-WHITESPACE-SCAN-QUADRATIC-1). A filterable list
// or a row of unused templates has this shape.
//
// Counted, not timed: the builder reports how many siblings it examined, and
// that number must grow with the list, not with its square.
TEST(LayoutCostTest, WhitespaceBetweenHiddenSiblingsIsScannedOnceNotOncePerNode) {
    struct Scan {
        uint64_t visits = 0;
        size_t boxes = 0;
    };
    const auto build = [](int hidden_siblings, std::string_view tail) {
        std::string html = "<div><b>x</b>";
        for (int i = 0; i < hidden_siblings; ++i) {
            html += " <s hidden></s>";
        }
        html += tail;
        html += "</div>";
        Hummingbird::Core::ArenaAllocator arena(1 << 20);
        auto parsed = Hummingbird::Html::Parser(arena, html).parse();
        Stylesheet sheet = Parser("body, div { margin: 0; padding: 0; }").parse();
        StyleEngine engine;
        engine.apply(sheet, parsed.dom.get());
        TreeBuilder::reset_whitespace_sibling_visits();
        auto root = TreeBuilder().build(parsed.dom.get());
        return Scan{TreeBuilder::whitespace_sibling_visits(), root ? count_boxes(*root) : 0};
    };

    // Nothing on a line follows the run: every space is dropped, and the old
    // code found that out again for each of them.
    const Scan small = build(200, "");
    const Scan large = build(1600, "");
    ASSERT_GT(small.boxes, 0u);
    EXPECT_EQ(small.boxes, large.boxes) << "the hidden elements and the spaces between them make no boxes";
    ASSERT_GT(small.visits, 0u) << "the counter is not wired to the scan this test is about";
    EXPECT_LE(large.visits, 2u * 1600u)
        << "each sibling is looked at a bounded number of times; " << large.visits << " visits for 1600 spaces";
    EXPECT_LT(large.visits, small.visits * 12)
        << "8x the siblings cost " << (static_cast<double>(large.visits) / small.visits) << "x the visits ("
        << small.visits << " at 200, " << large.visits << " at 1600)";

    // The same run with an inline at its end: the answer is "yes" now, one
    // space is kept (the first), and the cost is the same single scan.
    const Scan closed = build(1600, " <b>y</b>");
    EXPECT_EQ(closed.boxes, large.boxes + 3) << "the kept space, and <b>y</b> with its text";
    EXPECT_LE(closed.visits, 2u * 1601u + 2u) << closed.visits << " visits for 1601 spaces";
    std::cout << "[whitespace-scan] 200 spaces: " << small.visits << " visits; 1600: " << large.visits
              << "; 1600 closed by an inline: " << closed.visits << "\n";
}
