#include "layout/grid/GridBox.h"

#include <algorithm>
#include <optional>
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

    const std::vector<GridTrack> empty_tracks;
    const std::vector<GridTrack>& col_tracks = style ? style->grid_template_columns : empty_tracks;
    const std::vector<GridTrack>& row_tracks = style ? style->grid_template_rows : empty_tracks;
    const GridTrack auto_row = style ? style->grid_auto_rows : GridTrack::automatic();
    const float column_gap = style ? style->column_gap : 0.0f;
    const float row_gap = style ? style->row_gap : 0.0f;

    // A grid always has at least one column; without an explicit template it is a
    // single flexible column (items stack in one column).
    const int num_cols = std::max<int>(1, static_cast<int>(col_tracks.size()));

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
            item.row_span = std::max(1, child_style->grid_row.span);
            // Explicit 1-based lines -> 0-based, or -1 for auto-placement.
            item.col = child_style->grid_column.line > 0 ? child_style->grid_column.line - 1 : -1;
            item.row = child_style->grid_row.line > 0 ? child_style->grid_row.line - 1 : -1;
        }
        items.push_back(item);
    }

    // --- Placement: row-major auto-placement honoring explicit lines/spans. ---
    std::vector<std::vector<char>> occupied;  // occupied[row][col]
    auto ensure_rows = [&](int row) {
        while (static_cast<int>(occupied.size()) <= row) {
            occupied.emplace_back(num_cols, 0);
        }
    };
    auto fits = [&](int row, int col, int rspan, int cspan) {
        if (col < 0 || col + cspan > num_cols || row < 0) {
            return false;
        }
        ensure_rows(row + rspan - 1);
        for (int r = row; r < row + rspan; ++r) {
            for (int c = col; c < col + cspan; ++c) {
                if (occupied[r][c]) return false;
            }
        }
        return true;
    };
    auto mark = [&](int row, int col, int rspan, int cspan) {
        ensure_rows(row + rspan - 1);
        for (int r = row; r < row + rspan; ++r) {
            for (int c = col; c < col + cspan; ++c) {
                occupied[r][c] = 1;
            }
        }
    };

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
            row = 0;
            while (!fits(row, col, rspan, cspan)) ++row;
        } else if (row >= 0) {
            col = 0;
            while (col + cspan <= num_cols && !fits(row, col, rspan, cspan)) ++col;
            if (col + cspan > num_cols) col = 0;  // no fit: overlap at column 0 (edge case)
        } else {
            row = cursor_row;
            col = cursor_col;
            while (true) {
                if (col + cspan > num_cols) {
                    col = 0;
                    ++row;
                    continue;
                }
                if (fits(row, col, rspan, cspan)) break;
                ++col;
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
        mark(row, col, rspan, cspan);
    }

    const int num_rows = std::max<int>(1, static_cast<int>(occupied.size()));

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
