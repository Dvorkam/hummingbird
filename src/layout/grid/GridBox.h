#pragma once

#include <cstdint>
#include <memory>

#include "layout/block/BlockBox.h"
#include "style/types/GridLimits.h"

namespace Hummingbird::Layout {

// Grid container (display: grid). MVP scope (T-LAYOUT-GRID-1): fixed/fr/%/auto
// column and row tracks (repeat() expanded at parse), row/column gaps, row-major
// auto-placement, and line/span item placement (grid-column / grid-row). Items
// stretch to fill their cell by default. Not covered: minmax(), auto-fill/fit,
// named lines/areas, grid-auto-flow: column, and content-sized `auto` tracks
// (auto is treated as a flexible 1fr track for now).
class GridBox : public BlockBox {
public:
    static std::unique_ptr<GridBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<GridBox>(new GridBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

    // The most tracks a grid has on one axis from its TEMPLATE and from the
    // lines its items name; what lies beyond is dropped, and an item placed
    // there is moved inside (CSS Grid 1 section 5.4, "Limiting Large Grids":
    // a UA may clamp the grid to a limit of its own, and an item outside it
    // "must be clamped to within this limited grid"). Rows that items fill by
    // auto-placement are not counted against it but against `kMaxRows`: two
    // thousand items in one column are two thousand rows.
    //
    // Without it the page chose the size of the grid's bookkeeping:
    // `repeat(auto-fit, <1000 tracks of 0.001px>)` in a 1000px container was a
    // million columns and one layout took 231 s, and `grid-row: 2000000000`
    // asked for two thousand million rows (T-LAYOUT-GRID-AUTO-FIT-FREEZE-1).
    //
    // The number is the CSS parser's, by definition: one constant, so the
    // list the parser accepts and the list layout writes out cannot drift
    // apart. The specification says a limit "should accommodate lines in the
    // range [-10000, 10000]"; layout was measured linear in the tracks up to
    // there, and what keeps the number at 1000 for now is the computed style,
    // which holds a track list by value in every element the rule matches.
    static constexpr int kMaxTracks = Css::kMaxGridTracks;

    // The most rows a grid has, counting the ones placement makes. The same
    // section 5.4 clamp, on the one axis that grows without a template: an
    // item whose area would end past it is moved up so that it ends on the
    // last row, where it overlaps whatever is there.
    //
    // Rows were bounded by nothing but the page: every item may span
    // `kMaxTracks` rows, so ten thousand items in one column were five million
    // rows (a 250 KB page; 440 ms and a row record each), and a search for a
    // free row may have to pass every row there is. With the limit no item's
    // placement walks more than `kMaxRows` rows, whatever the page.
    //
    // Larger than `kMaxTracks` because a row made by placement costs one
    // record, not an entry in every matching element's style, and because
    // pages do have long grids: a list of N items in one column is N rows, and
    // a masonry grid with `grid-auto-rows: 1px` has a row for every pixel of
    // its height, ten thousand of them on a page 10 000px tall.
    //
    // The specification says a limit "should accommodate lines in the range
    // [-10000, 10000]". This is ten times that, because what happens past
    // the limit is not a slower or a shorter page but items painted on top of
    // each other, which a reader cannot interpret. It is not more, because
    // auto-placement of an item taller than one row still looks at the item's
    // whole span from every row its cursor passes (rows x span,
    // T-LAYOUT-GRID-AUTO-CURSOR-ROW-STEP-1): the worst page measured, ten
    // thousand auto-placed items a thousand rows high, takes a few hundred
    // milliseconds at this limit and would take seconds at a million.
    static constexpr int kMaxRows = 100000;

    // Track-sized steps taken by grid layout since the last reset: tracks
    // written out from a template, columns visited by the `auto-fit` collapse,
    // rows visited by placement. A cost counter in the manner of
    // `RenderObject::layout_call_count`, so a test can say "bounded by the
    // tracks and the items" where wall-clock cannot.
    static uint64_t track_step_count() { return s_track_steps; }
    static void reset_track_step_count() { s_track_steps = 0; }
    static void count_track_steps(uint64_t steps) { s_track_steps += steps; }

private:
    explicit GridBox(const DOM::Node* dom_node) : BlockBox(dom_node) {}

    inline static uint64_t s_track_steps = 0;
};

}  // namespace Hummingbird::Layout
