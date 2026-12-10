#include "layout/grid/GridBox.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <vector>

#include "layout/flow/FlowLayoutUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird {
class IGraphicsContext;
}  // namespace Hummingbird

namespace Hummingbird::Layout {

namespace {

using Css::ComputedStyle;
using GridTrack = ComputedStyle::GridTrack;

struct GridItem {
    RenderObject* box = nullptr;
    FlowLayout::ChildMargins margins;
    int col = 0;  // resolved 0-based column start
    int col_span = 1;
    int row = 0;  // resolved 0-based row start
    int row_span = 1;
    bool has_width = false;
    bool has_height = false;
    // This item will be laid out again once the tracks are sized, so stretch
    // retries inside it can be deferred to that pass. Honoured unconditionally:
    // a promise that is not kept has thrown away the retries it suppressed.
    bool restretch_promised = false;
    float natural_height = 0.0f;
};

// The track that sizes column/row index `i`: the explicit template track if one
// exists, else the implicit fallback (grid-auto-rows for rows; a flexible track
// for columns, which have no auto-columns support in this MVP).
GridTrack track_at(const std::vector<GridTrack>& tracks, int index, GridTrack fallback) {
    if (index >= 0 && index < static_cast<int>(tracks.size())) {
        return tracks[index];
    }
    return fallback;
}

// The content-box space an axis has for counting `repeat(auto-fill | auto-fit)`
// repetitions (CSS Grid 1 §7.2.3.2). `limit` is the size the repetitions must
// not overflow: the definite size, or failing that the max size. `minimum` is
// asked only when there is no limit.
struct AutoRepeatSpace {
    std::optional<float> limit;
    std::optional<float> minimum;
};

// The inline axis. In a definite pass the used content width is the answer,
// whatever produced it (`compute_box_metrics` has applied width, max-width and
// min-width already). In an intrinsic pass that width is a measurement probe,
// and only a length the author wrote is definite; a percentage has nothing to
// be a percentage of (`length_constrains`).
AutoRepeatSpace inline_auto_repeat_space(const ComputedStyle* style, SizeConstraint constraint, float content_width,
                                         const Metrics::Insets& insets) {
    if (!is_intrinsic_measurement(constraint)) {
        return {content_width, std::nullopt};
    }
    const auto written = [&](const std::optional<ComputedStyle::LengthValue>& length) -> std::optional<float> {
        if (!style || !length.has_value() || length->has_percent) {
            return std::nullopt;
        }
        return Metrics::content_width(Metrics::resolve_border_box_width(style, length->px, insets), insets);
    };
    if (!style) {
        return {};
    }
    if (const auto width = written(style->width)) {
        return {width, std::nullopt};
    }
    return {written(style->max_width), written(style->min_width)};
}

// A track list with its auto-repeat group written out, and where the
// repetitions sit in it.
struct ExpandedTracks {
    std::vector<GridTrack> tracks;
    int repeat_begin = 0;         // index of the first repeated track
    int repeat_end = 0;           // one past the last
    bool collapse_empty = false;  // `auto-fit`
};

// How many times the group is repeated: the largest count whose tracks and
// gaps do not overflow `space.limit`; with no limit, the smallest count that
// reaches `space.minimum`; with neither, one. Never less than one. Explicit
// tracks beside the group take their share first, and a track with no definite
// size (fr, auto) counts as zero.
//
// And never more than fit under `GridBox::kMaxTracks` beside the explicit
// tracks. The ceiling is on TRACKS: it used to be 1000 repetitions, which for a
// group of G tracks is 1000 * G columns.
int auto_repeat_count(const std::vector<GridTrack>& explicit_tracks, const ComputedStyle::GridAutoRepeat& repeat,
                      float gap, const AutoRepeatSpace& space) {
    const size_t group_size = std::max<size_t>(1, repeat.tracks.size());
    const size_t limit = static_cast<size_t>(GridBox::kMaxTracks);
    const size_t room_for_tracks = limit > explicit_tracks.size() ? limit - explicit_tracks.size() : 0;
    const int max_repetitions = static_cast<int>(std::max<size_t>(1, room_for_tracks / group_size));
    const std::optional<float> target = space.limit.has_value() ? space.limit : space.minimum;
    if (!target.has_value()) {
        return 1;
    }
    const auto counted = [&](const GridTrack& track) {
        switch (track.kind) {
            case GridTrack::Kind::Fixed:
                return std::max(0.0f, track.value);
            case GridTrack::Kind::Percent:
                return std::max(0.0f, track.value * 0.01f * *target);
            case GridTrack::Kind::Fr:
            case GridTrack::Kind::Auto:
                return 0.0f;
        }
        return 0.0f;
    };
    const float explicit_count = static_cast<float>(explicit_tracks.size());
    float taken = (explicit_count - 1.0f) * gap;  // N groups add N * group_count gaps
    for (const auto& track : explicit_tracks) {
        taken += counted(track);
    }
    float per_repetition = static_cast<float>(repeat.count_sizes.size()) * gap;
    for (const auto& track : repeat.count_sizes) {
        per_repetition += counted(track);
    }
    if (per_repetition <= 0.0f) {
        return 1;
    }
    // A sum of float tracks that is an exact fit must count as a fit: a
    // hundredth of a pixel of slack, on the space and not on the ratio.
    constexpr float kSlack = 0.01f;
    const float room = *target - taken;
    const float count = space.limit.has_value() ? std::floor((room + kSlack) / per_repetition)
                                                : std::ceil((room - kSlack) / per_repetition);
    return static_cast<int>(std::clamp(count, 1.0f, static_cast<float>(max_repetitions)));
}

// Drops the tracks past `GridBox::kMaxTracks`. One repetition of a group is
// always written out, and an explicit list is whatever the style holds, so
// either can still be longer than the grid may be.
void drop_tracks_past_the_limit(ExpandedTracks& expanded) {
    const size_t limit = static_cast<size_t>(GridBox::kMaxTracks);
    if (expanded.tracks.size() > limit) {
        expanded.tracks.resize(limit);
    }
    const int count = static_cast<int>(expanded.tracks.size());
    expanded.repeat_begin = std::min(expanded.repeat_begin, count);
    expanded.repeat_end = std::min(expanded.repeat_end, count);
    GridBox::count_track_steps(expanded.tracks.size());
}

ExpandedTracks expand_auto_repeat(const std::vector<GridTrack>& explicit_tracks,
                                  const ComputedStyle::GridAutoRepeat& repeat, float gap,
                                  const AutoRepeatSpace& space) {
    ExpandedTracks expanded;
    if (repeat.mode == ComputedStyle::GridAutoRepeat::Mode::None || repeat.tracks.empty()) {
        expanded.tracks = explicit_tracks;
        drop_tracks_past_the_limit(expanded);
        return expanded;
    }
    const int count = auto_repeat_count(explicit_tracks, repeat, gap, space);
    const size_t insert_at = std::min(repeat.insert_at, explicit_tracks.size());
    expanded.tracks.assign(explicit_tracks.begin(), explicit_tracks.begin() + static_cast<std::ptrdiff_t>(insert_at));
    expanded.repeat_begin = static_cast<int>(expanded.tracks.size());
    for (int i = 0; i < count; ++i) {
        expanded.tracks.insert(expanded.tracks.end(), repeat.tracks.begin(), repeat.tracks.end());
    }
    expanded.repeat_end = static_cast<int>(expanded.tracks.size());
    expanded.tracks.insert(expanded.tracks.end(), explicit_tracks.begin() + static_cast<std::ptrdiff_t>(insert_at),
                           explicit_tracks.end());
    expanded.collapse_empty = repeat.mode == ComputedStyle::GridAutoRepeat::Mode::AutoFit;
    drop_tracks_past_the_limit(expanded);
    return expanded;
}

// Which cells hold an item: for each row, the column ranges that are taken,
// sorted, disjoint and merged where they touch.
//
// This was a rows x columns matrix of flags, which is the grid's AREA: every
// item spanning the grid wrote all of it, and an item on a far row line
// allocated every row before it at full width. A row here costs what was
// placed in it -- one range, for a row filled left to right.
class GridOccupancy {
public:
    // One past the last row any item was placed in.
    int row_count() const { return static_cast<int>(m_rows.size()); }

    // The first column at or after `col` from which `cspan` columns are free
    // in every row of [row, row + rspan). Not bounded by the grid's width: the
    // caller compares the answer with its column count.
    int first_free_column(int row, int rspan, int col, int cspan) const {
        const int last = std::min(row + rspan, row_count());
        bool moved = true;
        while (moved) {
            moved = false;
            for (int r = row; r < last; ++r) {
                GridBox::count_track_steps(1);
                const auto blocker = first_range_ending_after(m_rows[r], col);
                if (blocker != m_rows[r].end() && blocker->begin < col + cspan) {
                    col = blocker->end;
                    moved = true;
                }
            }
        }
        return col;
    }

    // The first row of [row, row + rspan) in which some of the `cspan` columns
    // from `col` are taken, or -1 when the whole area is free.
    int first_blocked_row(int row, int rspan, int col, int cspan) const {
        const int last = std::min(row + rspan, row_count());
        for (int r = row; r < last; ++r) {
            GridBox::count_track_steps(1);
            const auto blocker = first_range_ending_after(m_rows[r], col);
            if (blocker != m_rows[r].end() && blocker->begin < col + cspan) {
                return r;
            }
        }
        return -1;
    }

    // The first row from which an item of this span fits at `col`, and never
    // a row from which it would end past `row_limit`: with no fit above it the
    // answer is the last area inside the limit, taken or not.
    //
    // Cells are only ever taken, never given back, so a row that did not fit
    // one item does not fit the next one asking the same question. Three
    // things follow, and each removes a walk that the page could multiply:
    //  - the search for one (column, spans) resumes where its last one ended.
    //    A thousand items in `grid-column: 2` walked the column from the top
    //    a thousand times;
    //  - it never starts above the first row in which these columns are free
    //    AT ALL, which is remembered per (column, column span) and so shared
    //    by every row span. An area cannot start on a taken row whatever its
    //    height. Without it each new row span walked the column from the top:
    //    ten thousand items with a thousand different spans took 13.7 s;
    //  - a candidate that fails on its Nth row is followed by the row after
    //    that one, not by the next row: no area starting in between can avoid
    //    the same taken row. So one search visits a row once.
    int first_free_row(int col, int rspan, int cspan, int row_limit) {
        const uint64_t columns_key = (static_cast<uint64_t>(col) << 40) | (static_cast<uint64_t>(cspan) << 20);
        int& first_open_row = m_first_open_row[columns_key];
        while (first_blocked_row(first_open_row, 1, col, cspan) >= 0) {
            ++first_open_row;
        }
        const int last_start = std::max(0, row_limit - rspan);
        int& row = m_first_candidate_row[columns_key | static_cast<uint64_t>(rspan)];
        row = std::max(row, first_open_row);
        while (row < last_start) {
            const int blocked = first_blocked_row(row, rspan, col, cspan);
            if (blocked < 0) break;
            row = blocked + 1;
        }
        row = std::min(row, last_start);
        return row;
    }

    void mark(int row, int rspan, int col, int cspan) {
        if (row_count() < row + rspan) {
            m_rows.resize(static_cast<size_t>(row + rspan));
        }
        for (int r = row; r < row + rspan; ++r) {
            GridBox::count_track_steps(1);
            auto& ranges = m_rows[r];
            ColumnRange added{col, col + cspan};
            // Every range that overlaps or touches the new one becomes part of it.
            const auto first = std::partition_point(ranges.begin(), ranges.end(),
                                                    [&](const ColumnRange& range) { return range.end < added.begin; });
            auto last = first;
            for (; last != ranges.end() && last->begin <= added.end; ++last) {
                added.begin = std::min(added.begin, last->begin);
                added.end = std::max(added.end, last->end);
            }
            if (first == last) {
                ranges.insert(first, added);
            } else {
                *first = added;
                ranges.erase(std::next(first), last);
            }
        }
    }

private:
    struct ColumnRange {
        int begin = 0;
        int end = 0;  // one past the last column
    };

    static std::vector<ColumnRange>::const_iterator first_range_ending_after(const std::vector<ColumnRange>& ranges,
                                                                             int col) {
        return std::partition_point(ranges.begin(), ranges.end(),
                                    [&](const ColumnRange& range) { return range.end <= col; });
    }

    std::vector<std::vector<ColumnRange>> m_rows;
    // Keyed by column and column span: the first row where those columns are free.
    std::unordered_map<uint64_t, int> m_first_open_row;
    // Keyed by column and both spans: where the last search for a row ended.
    std::unordered_map<uint64_t, int> m_first_candidate_row;
};

float horizontal_margins(const GridItem& item) {
    return item.margins.left + item.margins.right;
}
float vertical_margins(const GridItem& item) {
    return item.margins.top + item.margins.bottom;
}

}  // namespace

void GridBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const SizeConstraint constraint = input.constraint;
    const auto* style = get_computed_style();
    Metrics::BoxMetrics metrics =
        Metrics::compute_box_metrics(*this, input, m_rect, Metrics::BoxWidthPolicy::WidthAndMax);
    const Metrics::Insets insets = metrics.insets;
    const float content_width = metrics.content_width;
    // What this grid offers as a containing-block height: its own content
    // height when it has a definite one. Percentage ROW tracks and the items'
    // own percentage heights both resolve against it.
    const std::optional<float> container_content_height = Metrics::offered_content_height(*this, input, insets);

    const GridTrack auto_row = style ? style->grid_auto_rows : GridTrack::automatic();
    const float column_gap = style ? style->column_gap : 0.0f;
    const float row_gap = style ? style->row_gap : 0.0f;

    // The track lists, with any `repeat(auto-fill | auto-fit, ...)` written out
    // for the space this container has. Rows count against a definite height
    // only (no max-height / min-height step yet).
    ExpandedTracks columns;
    ExpandedTracks rows;
    if (style) {
        columns = expand_auto_repeat(style->grid_template_columns, style->grid_auto_repeat_columns, column_gap,
                                     inline_auto_repeat_space(style, constraint, content_width, insets));
        rows = expand_auto_repeat(style->grid_template_rows, style->grid_auto_repeat_rows, row_gap,
                                  AutoRepeatSpace{container_content_height, std::nullopt});
    }
    std::vector<GridTrack>& col_tracks = columns.tracks;
    const std::vector<GridTrack>& row_tracks = rows.tracks;

    // A grid always has at least one column; without an explicit template it is a
    // single flexible column (items stack in one column).
    int num_cols = std::max<int>(1, static_cast<int>(col_tracks.size()));

    // Collect in-flow items and read their placement.
    std::vector<GridItem> items;
    items.reserve(m_children.size());
    for (auto& child : m_children) {
        const auto* child_style = child->get_computed_style();
        if (Positioning::is_out_of_flow(child_style)) {
            continue;
        }
        GridItem item;
        item.box = child.get();
        // Percentages here are provisional: a grid item's containing block is
        // its GRID AREA, and neither placement nor track sizing has run yet, so
        // there is no area to measure against. Re-resolved below the moment
        // there is. The px half is right immediately and is all most items have.
        item.margins = FlowLayout::compute_child_margins(child_style, false, 0.0f, constraint);
        if (child_style) {
            item.has_width = child_style->width.has_value();
            item.has_height = child_style->height.has_value();
            item.col_span = std::clamp(child_style->grid_column.span, 1, num_cols);
            // A row line or span past the limit is moved inside it, the area
            // keeping as much of its span as fits (CSS Grid 1 section 5.4).
            // Columns need no such step: there are no implicit columns, so a
            // column line is clamped to the tracks the template made, below.
            item.row_span = std::clamp(child_style->grid_row.span, 1, kMaxTracks);
            // Explicit 1-based lines -> 0-based, or -1 for auto-placement.
            item.col = child_style->grid_column.line > 0 ? std::min(child_style->grid_column.line, kMaxTracks) - 1 : -1;
            item.row = child_style->grid_row.line > 0
                           ? std::min(child_style->grid_row.line - 1, kMaxTracks - item.row_span)
                           : -1;
        }
        items.push_back(item);
    }

    // --- Placement: row-major auto-placement honoring explicit lines/spans. ---
    GridOccupancy occupied;
    // For `auto-fit`: the columns some item covers.
    std::vector<char> column_used(columns.collapse_empty ? static_cast<size_t>(num_cols) : 0, 0);

    int cursor_row = 0;
    int cursor_col = 0;
    for (auto& item : items) {
        const int cspan = item.col_span;
        const int rspan = item.row_span;
        int col = item.col;  // -1 = auto
        int row = item.row;  // -1 = auto
        if (col >= 0 && col + cspan > num_cols) {
            col = std::max(0, num_cols - cspan);
        }

        if (col >= 0 && row >= 0) {
            // Fully explicit.
        } else if (col >= 0) {
            row = occupied.first_free_row(col, rspan, cspan, kMaxRows);
        } else if (row >= 0) {
            col = occupied.first_free_column(row, rspan, 0, cspan);
            if (col + cspan > num_cols) col = 0;  // no fit: overlap at column 0 (edge case)
        } else {
            // The cursor stops at the last area inside the row limit: an
            // item with no room above it is put there, at column 0, over
            // whatever is there (CSS Grid 1 section 5.4), and so is every
            // item after it.
            const int last_start = kMaxRows - rspan;
            row = std::min(cursor_row, last_start);
            col = row == cursor_row ? cursor_col : 0;
            while (true) {
                if (col + cspan <= num_cols) {
                    col = occupied.first_free_column(row, rspan, col, cspan);
                }
                if (col + cspan <= num_cols) break;
                col = 0;
                if (row == last_start) break;
                ++row;
            }
            cursor_row = row;
            cursor_col = col + cspan;
            if (cursor_col >= num_cols) {
                cursor_col = 0;
                ++cursor_row;
            }
        }
        item.col = col;
        item.row = row;
        occupied.mark(row, rspan, col, cspan);
        if (!column_used.empty()) {
            std::fill(column_used.begin() + col, column_used.begin() + col + cspan, static_cast<char>(1));
        }
    }

    // `auto-fit`: a repetition's track that holds no item collapses to nothing,
    // and the gaps on either side of it collapse into one (CSS Grid 1
    // section 7.2.3.2). A track no item touches can simply leave the grid, with
    // the columns after it moving down: the same geometry, and nothing
    // downstream has to know about zero-width tracks or uneven gaps. Columns
    // only: this grid creates no row beyond the last one an item is placed in,
    // so a repeated row is empty only between explicitly placed items.
    //
    // One pass, each kept track moved once to its final place. Erasing the
    // empty ones one at a time from the front moved every later track for each
    // of them, which is the square of the track count.
    if (columns.collapse_empty) {
        std::vector<int> new_index(num_cols, 0);
        int kept = 0;
        for (int c = 0; c < num_cols; ++c) {
            const bool empty = c >= columns.repeat_begin && c < columns.repeat_end && !column_used[c];
            new_index[c] = kept;
            if (!empty) {
                col_tracks[kept] = col_tracks[c];
                ++kept;
            }
        }
        count_track_steps(static_cast<uint64_t>(num_cols));
        col_tracks.resize(static_cast<size_t>(kept));
        // An item always sits in columns that are not empty, so its span stays
        // contiguous; with no items at all one column remains, as for any grid.
        for (auto& item : items) {
            item.col = new_index[item.col];
        }
        num_cols = std::max(1, kept);
    }

    const int num_rows = std::max(1, occupied.row_count());

    // --- Column track sizing. Fixed/percent take their size; fr (and auto,
    // treated as 1fr) share the remaining free space. ---
    std::vector<float> col_width(num_cols, 0.0f);
    float sum_fixed_cols = 0.0f;
    float sum_col_fr = 0.0f;
    std::vector<float> col_fr(num_cols, 0.0f);
    for (int c = 0; c < num_cols; ++c) {
        GridTrack track = track_at(col_tracks, c, GridTrack::fr(1.0f));
        switch (track.kind) {
            case GridTrack::Kind::Fixed:
                col_width[c] = std::max(0.0f, track.value);
                sum_fixed_cols += col_width[c];
                break;
            case GridTrack::Kind::Percent:
                col_width[c] = std::max(0.0f, track.value * 0.01f * content_width);
                sum_fixed_cols += col_width[c];
                break;
            case GridTrack::Kind::Fr:
                col_fr[c] = std::max(0.0f, track.value);
                sum_col_fr += col_fr[c];
                break;
            case GridTrack::Kind::Auto:
                col_fr[c] = 1.0f;  // MVP: auto column behaves as 1fr
                sum_col_fr += 1.0f;
                break;
        }
    }
    const float col_gap_total = column_gap * static_cast<float>(num_cols - 1);
    const float col_free = std::max(0.0f, content_width - sum_fixed_cols - col_gap_total);
    for (int c = 0; c < num_cols; ++c) {
        if (col_fr[c] > 0.0f && sum_col_fr > 0.0f) {
            col_width[c] = col_free * (col_fr[c] / sum_col_fr);
        }
    }

    std::vector<float> col_offset(num_cols, 0.0f);
    {
        float x = insets.left;
        for (int c = 0; c < num_cols; ++c) {
            col_offset[c] = x;
            x += col_width[c] + column_gap;
        }
    }
    auto span_width = [&](int col, int cspan) {
        float w = 0.0f;
        for (int c = col; c < col + cspan && c < num_cols; ++c) {
            w += col_width[c];
        }
        return w + column_gap * static_cast<float>(cspan - 1);
    };

    // --- Percentage margins, now that each item has an area to measure. ---
    //
    // The container's content width is the wrong basis and not merely an
    // approximation of the right one: in a `100px 300px` grid a
    // `margin-left: 50%` item in the first track took half of the container's
    // 400 and was pushed clean out of its own 100px cell, on top of the item
    // beside it. A spanning item's area is its tracks AND the gaps it covers,
    // which is what `span_width` already returns.
    for (auto& item : items) {
        item.margins = FlowLayout::compute_child_margins(item.box->get_computed_style(), false,
                                                         span_width(item.col, item.col_span), constraint);
    }

    // --- Lay each item out at its cell width to learn its natural height. ---
    for (auto& item : items) {
        const float cell_w = span_width(item.col, item.col_span);
        const float inner_w = std::max(0.0f, cell_w - horizontal_margins(item));
        // Will this item be laid out again once the tracks are sized? Only then
        // may the stretch retries inside it be deferred to that pass -- and this
        // pass is precisely the one whose results the retry discards, so
        // deferring is the difference between polynomial and exponential.
        // Nested stretching grids measured 37 / 317 / 2557 calls at depths 3, 6
        // and 9 without it.
        //
        // Conservative on purpose: neither "this area's height is definite" nor
        // "this item stretches" is knowable until the tracks exist, so the
        // promise is made on the only thing that IS knowable here -- whether
        // anything under the item could read a height at all -- and honoured
        // unconditionally below. An item that turns out to need neither pays one
        // extra layout; the alternative is a promise that is not kept, which
        // silently discards every retry underneath it.
        item.restretch_promised = item.box->subtree_needs_definite_height() && !Metrics::stretch_retry_is_deferred();
        Metrics::DeferredStretchScope deferred(item.restretch_promised);
        item.box->layout(context, {{0.0f, 0.0f, inner_w, 0.0f}, constraint, cell_w});
        item.natural_height = item.box->get_rect().height;
    }

    // --- Row track sizing. Fixed rows take their size; auto/fr rows are sized to
    // their content (single-row items first, then spanning items top up). ---
    std::vector<float> row_height(num_rows, 0.0f);
    std::vector<char> row_fixed(num_rows, 0);
    for (int r = 0; r < num_rows; ++r) {
        GridTrack track = track_at(row_tracks, r, auto_row);
        if (track.kind == GridTrack::Kind::Fixed) {
            row_height[r] = std::max(0.0f, track.value);
            row_fixed[r] = 1;
        } else if (track.kind == GridTrack::Kind::Percent && container_content_height.has_value()) {
            // A percentage ROW needs a definite container height. The grid used
            // to have no way of knowing one -- the comment here said so -- and
            // fell back to content sizing. Story 10.4.2 supplies it, so
            // `grid-template-rows: 50%` on a `height: 400px` grid is 200px, the
            // same way a percentage COLUMN has always resolved against the
            // container's width a few lines above. Without a definite height it
            // still falls through to content sizing, which is what CSS asks for.
            row_height[r] = std::max(0.0f, track.value * 0.01f * *container_content_height);
            row_fixed[r] = 1;
        }
    }
    for (const auto& item : items) {
        if (item.row_span == 1 && item.row < num_rows && !row_fixed[item.row]) {
            row_height[item.row] = std::max(row_height[item.row], item.natural_height + vertical_margins(item));
        }
    }
    for (const auto& item : items) {
        if (item.row_span <= 1) continue;
        float spanned = row_gap * static_cast<float>(item.row_span - 1);
        int last_flexible = -1;
        for (int r = item.row; r < item.row + item.row_span && r < num_rows; ++r) {
            spanned += row_height[r];
            if (!row_fixed[r]) last_flexible = r;
        }
        const float needed = item.natural_height + vertical_margins(item);
        if (needed > spanned && last_flexible >= 0) {
            row_height[last_flexible] += needed - spanned;
        }
    }

    std::vector<float> row_offset(num_rows, 0.0f);
    {
        float y = insets.top;
        for (int r = 0; r < num_rows; ++r) {
            row_offset[r] = y;
            y += row_height[r] + row_gap;
        }
    }
    auto span_height = [&](int row, int rspan) {
        float h = 0.0f;
        for (int r = row; r < row + rspan && r < num_rows; ++r) {
            h += row_height[r];
        }
        return h + row_gap * static_cast<float>(rspan - 1);
    };
    // Is the height of this item's grid AREA definite? Only if every track it
    // covers is: a track sized from its content is not a containing block, it is
    // a consequence of one, and resolving a percentage against it is how a box
    // ends up scaling with whatever is inside it.
    auto area_height_is_definite = [&](const GridItem& item) {
        for (int r = item.row; r < item.row + item.row_span && r < num_rows; ++r) {
            if (!row_fixed[r]) {
                return false;
            }
        }
        return true;
    };

    // --- Position + stretch each item into its cell. ---
    for (auto& item : items) {
        const float cell_x = col_offset[std::min(item.col, num_cols - 1)];
        const float cell_y = row_offset[std::min(item.row, num_rows - 1)];
        const float cell_w = span_width(item.col, item.col_span);
        const float cell_h = span_height(item.row, item.row_span);
        const float inner_w = std::max(0.0f, cell_w - horizontal_margins(item));
        const float inner_h = std::max(0.0f, cell_h - vertical_margins(item));

        // No second layout here, in the ordinary case. The measuring pass above
        // ran at THIS width — `inner_w` is computed the same way in both loops
        // and nothing between them can change it — so laying the item out again
        // reproduces the rect it already has, at the cost of its whole subtree.
        // That is an unconditional doubling per nesting level, and nested grids
        // multiply it (T-PERF-LAYOUT-CALL-MULTIPLIER-1).
        Rect rect = item.box->get_rect();
        const bool stretches_vertically = !item.has_height && inner_h > rect.height;
        // The HEIGHT is the exception, and only when something under the item
        // can notice. An item's containing block is its grid AREA, and until the
        // tracks were sized there was no area to state — so the measuring pass
        // above ran with no containing-block height at all, and the stretch that
        // follows was applied to the rect after its contents were laid out for a
        // different one. Same stale-height shape as the table row's stretch;
        // same fix, gated the same way, so a subtree with no percentage length
        // in it still costs exactly one layout.
        const bool area_height_definite = area_height_is_definite(item);
        if (item.restretch_promised) {
            // The promised redo, run whether or not the area turned out to be
            // definite and whether or not the item grew: the pass above deferred
            // every stretch retry underneath this item on the strength of this
            // call.
            LayoutInput restretch{Rect{0.0f, 0.0f, inner_w, 0.0f}, constraint, cell_w,
                                  area_height_definite ? std::optional<float>(cell_h) : std::nullopt};
            if (stretches_vertically) {
                restretch.imposed_height = inner_h;
            }
            item.box->layout(context, restretch);
            rect = item.box->get_rect();
        }
        rect.x = cell_x + item.margins.left;
        rect.y = cell_y + item.margins.top;
        if (!item.has_width) {
            // Default `justify-self: stretch` -- which still respects the item's
            // own min/max-width (CSS Box Alignment 3 §6.1). The item was laid
            // out at `inner_w` and a block already clamped itself there, so for
            // it this changes nothing; it is a box that did NOT fill the area
            // that this used to pull out to the full track regardless, a
            // `max-width: 100px` item drawn 300px wide around 100px of content.
            // Same basis the item's own layout resolved its percentages
            // against: the grid AREA, not the area less the item's margins.
            const std::optional<float> percent_basis =
                is_intrinsic_measurement(constraint) ? std::nullopt : std::optional<float>(cell_w);
            rect.width = Metrics::clamp_border_box_width_to_min_max(
                item.box->get_computed_style(), Metrics::compute_insets(*item.box), inner_w, percent_basis);
        }
        if (!item.has_height && inner_h > rect.height) {
            rect.height = inner_h;  // default align-self: stretch
        }
        item.box->set_rect(rect);
    }

    // --- Container height. ---
    float tracks_height = row_gap * static_cast<float>(num_rows - 1);
    for (int r = 0; r < num_rows; ++r) {
        tracks_height += row_height[r];
    }
    m_rect.height = insets.top + tracks_height + insets.bottom;

    if (style) {
        auto resolve_height = [&](const ComputedStyle::LengthValue& value) -> std::optional<float> {
            const auto resolved = Metrics::resolve_percent_axis(value, input.percent_height_basis);
            if (!resolved.has_value()) {
                return std::nullopt;
            }
            return Metrics::resolve_border_box_height(style, *resolved, insets);
        };
        // An authored height IS the used height: tracks taller than it overflow
        // the grid rather than growing it, as a block's content does. This was a
        // `max` -- a floor -- so a `height: 50px` grid holding a 200px row took
        // 200px of the page.
        if (style->height.has_value()) {
            if (auto target = resolve_height(*style->height)) {
                m_rect.height = *target;
            }
        }
        if (style->min_height.has_value()) {
            if (auto target = resolve_height(*style->min_height)) {
                m_rect.height = std::max(m_rect.height, *target);
            }
        }
        if (style->max_height.has_value()) {
            if (auto target = resolve_height(*style->max_height)) {
                m_rect.height = std::min(m_rect.height, *target);
            }
        }
    }
}

}  // namespace Hummingbird::Layout
