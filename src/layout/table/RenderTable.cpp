#include "layout/table/RenderTable.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/dom/Element.h"
#include "core/utils/Log.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "layout/table/TableBorderPainter.h"
#include "layout/table/TableColumnLayout.h"
#include "layout/table/TableDebug.h"

namespace Hummingbird {
class IGraphicsContext;
}  // namespace Hummingbird

namespace Hummingbird::Layout {

namespace {
constexpr float kTableMeasureWidth = 100000.0f;

float layout_table_children(RenderTable& table, IGraphicsContext& context, const Metrics::Insets& insets,
                            float content_width, const std::vector<float>& column_widths, SizeConstraint constraint) {
    float cursor_y = insets.top;
    for (const auto& child : table.get_children()) {
        if (auto* section = dynamic_cast<RenderTableSection*>(child.get())) {
            Rect section_bounds{insets.left, cursor_y, content_width, 0.0f};
            section->layout_rows(context, section_bounds, column_widths, constraint);
            cursor_y += section->get_rect().height;
            continue;
        }
        if (auto* row = dynamic_cast<RenderTableRow*>(child.get())) {
            Rect row_bounds{insets.left, cursor_y, content_width, 0.0f};
            row->layout_row(context, row_bounds, column_widths, constraint);
            cursor_y += row->get_rect().height;
        }
    }
    return cursor_y + insets.bottom;
}

}  // namespace

void RenderTable::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const SizeConstraint constraint = input.constraint;
    const auto* style = get_computed_style();
    Metrics::Insets insets = Metrics::compute_insets(*this);
    float available_width = Metrics::compute_available_width(bounds, insets);
    auto plan = compute_table_column_layout(*this, context, available_width, constraint);

    m_rect.x = bounds.x;
    m_rect.y = bounds.y;
    m_rect.width = insets.left + plan.content_width + insets.right;
    m_rect.height = layout_table_children(*this, context, insets, plan.content_width, plan.column_widths, constraint);
}

void RenderTableSection::layout_rows(IGraphicsContext& context, const Rect& bounds,
                                     const std::vector<float>& column_widths, SizeConstraint constraint) {
    m_rect.x = bounds.x;
    m_rect.y = bounds.y;
    m_rect.width = bounds.width;

    float cursor_y = 0.0f;
    for (const auto& child : m_children) {
        auto* row = dynamic_cast<RenderTableRow*>(child.get());
        if (!row) {
            continue;
        }
        Rect row_bounds{0.0f, cursor_y, bounds.width, 0.0f};
        row->layout_row(context, row_bounds, column_widths, constraint);
        cursor_y += row->get_rect().height;
    }

    m_rect.height = cursor_y;
}

void RenderTableRow::layout_row(IGraphicsContext& context, const Rect& bounds, const std::vector<float>& column_widths,
                                SizeConstraint constraint) {
    m_rect.x = bounds.x;
    m_rect.y = bounds.y;

    float cursor_x = 0.0f;
    float row_height = 0.0f;
    size_t col = 0;
    struct LaidOutCell {
        RenderTableCell* cell;
        Rect bounds;
        float percent_basis;
        bool restretch_promised;
    };
    std::vector<LaidOutCell> laid_out;
    laid_out.reserve(m_children.size());

    for (const auto& child : m_children) {
        auto* cell = dynamic_cast<RenderTableCell*>(child.get());
        if (!cell) {
            continue;
        }
        size_t span = table_cell_colspan(*cell);
        if (span == 0) {
            span = 1;
        }
        float cell_width = 0.0f;
        size_t limit = std::min(column_widths.size(), col + span);
        for (size_t i = col; i < limit; ++i) {
            cell_width += column_widths[i];
        }
        Rect cell_bounds{cursor_x, 0.0f, cell_width, 0.0f};
        // Will this cell be laid out again once the row's height is known? Only
        // then may the stretch retries inside it be deferred to that pass -- and
        // this pass is the one the retry discards, so deferring is the whole
        // difference between polynomial and exponential. Nested tables measured
        // 149 / 9557 / 611669 layout calls at depths 3, 6 and 9 without it, the
        // worst of the four sites because a table already measures its columns
        // and the retry multiplied against that too.
        //
        // Made on the only thing knowable before the row exists -- whether
        // anything under the cell could read a height -- and honoured
        // unconditionally below, even when the cell turns out to be the tallest
        // and is not stretched at all. A promise that is not kept has silently
        // discarded every retry it suppressed.
        const bool promised = cell->subtree_needs_definite_height() && !Metrics::stretch_retry_is_deferred();
        {
            Metrics::DeferredStretchScope deferred(promised);
            cell->layout(context, {cell_bounds, constraint, cell_width});
        }
        // The bounds are kept so the stretch below can re-enter layout with the
        // SAME containing block the cell was first laid out in. Re-deriving it
        // from the rect would substitute the cell's used width for its column's
        // width, which are not the same number and would move the percentages
        // under it.
        laid_out.push_back({cell, cell_bounds, cell_width, promised});
        row_height = std::max(row_height, cell->get_rect().height);
        cursor_x += cell->get_rect().width;
        col += span;
    }

    // Cells stretch to the row's height. A row is as tall as its tallest cell,
    // and the others must grow to match — otherwise a short cell's BOX ends
    // above the row's baseline while its text sits on it, and anything painted
    // from that box (a background, a border) stops part-way up the line. On
    // Hacker News that showed as a line struck through the nav links, appearing
    // only once a taller cell in the same row forced the row to grow.
    //
    // This was `set_rect` alone, which resizes the BOX and leaves everything
    // inside it laid out for the height the cell had before — the stale-height
    // shape that `doc/dev_guide/width_resolution.md` names, and benign only for
    // as long as nothing inside a cell reads a containing-block height. Story
    // 10.4.2 made something read it: `height: 100%` on a cell's child resolved
    // against a cell that had not been stretched yet, so it came out zero.
    //
    // Re-entering layout at the decided size is the pattern 10.11.1/10.11.2
    // established, and it is only paid for where it can change an answer: a
    // subtree with no percentage length in it produces the same geometry at
    // either height, and a table is the last place to add a second layout of
    // every cell.
    for (const auto& entry : laid_out) {
        if (entry.restretch_promised) {
            LayoutInput restretch{entry.bounds, constraint, entry.percent_basis};
            restretch.imposed_height = row_height;
            entry.cell->layout(context, restretch);
            continue;
        }
        Rect stretched = entry.cell->get_rect();
        if (stretched.height == row_height) {
            continue;
        }
        stretched.height = row_height;
        entry.cell->set_rect(stretched);
    }

    m_rect.width = cursor_x;
    m_rect.height = row_height;
}

// The narrowest this cell can be: laid out at width 0 so every inline run wraps
// as hard as it can, the answer is the longest unbreakable unit
// (T-LAYOUT-TABLE-NO-SHRINK-1). Automatic table layout needs BOTH intrinsic
// sizes — max-content alone can only say how wide a column wants to be, never
// how far it may be squeezed when there is not enough room.
float RenderTableCell::measure_min_intrinsic_width(IGraphicsContext& context) {
    Metrics::ProbePassScope pass;
    // NOT zero. `InlineLineBuilder::should_wrap` reads a wrap width of 0 as
    // "never wrap" — that is how `white-space: nowrap` is expressed — so
    // measuring at 0 returns the widest possible line rather than the narrowest,
    // which is exactly backwards. The narrowest positive width instead: every
    // run then wraps at its first opportunity, each unbreakable unit lands on
    // its own line, and the widest line IS the min-content width.
    //
    // One value meaning both "no limit" and "no wrapping" is a real trap; filed
    // as T-LAYOUT-WRAP-WIDTH-SENTINEL-1.
    constexpr float kMinContentMeasureWidth = 1.0f;
    // Memoized for the pass. A table lays each cell's subtree out three times --
    // min-content, max-content, and once for real -- so a table inside a cell is
    // laid out three times over, and one inside THAT nine: 3^depth, measured at
    // 49,207 layout calls over 39 boxes at nine levels
    // (T-PERF-NESTED-TABLE-MEASUREMENT-1). The per-box chain showed it exactly,
    // 1 -> 3 -> 9 -> 27 down the nesting.
    if (const auto cached = Metrics::cached_cell_intrinsic_width(*this, /*min_content=*/true)) {
        return *cached;
    }
    const LayoutInput measure{{0.0f, 0.0f, kMinContentMeasureWidth, 0.0f}, SizeConstraint::MinContent};
    begin_direct_layout_pass(measure);
    BlockBox::layout_impl(context, measure);

    const auto* style = get_computed_style();
    const float padding_left = style ? style->padding.left : 0.0f;
    const float padding_right = style ? style->padding.right : 0.0f;
    const float border_left = style ? style->border_width.left : 0.0f;
    const float border_right = style ? style->border_width.right : 0.0f;
    const float inset_left = padding_left + border_left;
    const float inset_right = padding_right + border_right;

    const Metrics::Insets measure_insets{inset_left, inset_right, 0.0f, 0.0f};
    const float content_right =
        Metrics::intrinsic_content_right(*this, measure_insets, Metrics::IntrinsicSize::MinContent);
    const float result = std::max(content_right + inset_right, inset_left + inset_right);
    Metrics::cache_cell_intrinsic_width(*this, /*min_content=*/true, result);

    // Per-CELL tracing under the same flag as the column plan
    // (HB_DEBUG_TABLE_COLUMNS). The column plan names the column whose minimum
    // is wrong but not which cell in it produced the number, which is where the
    // Wikipedia infobox investigation stalled: column 1 reported min=100079
    // and there was no way to ask which cell said so.
    //
    // Only the cells that matter: a min-content wider than any real column is
    // the signal, and printing every cell of every table buries it.
    static const bool trace = std::getenv("HB_DEBUG_TABLE_COLUMNS") != nullptr;
    if (trace && result > 2000.0f) {
        const auto* element = dynamic_cast<const DOM::Element*>(get_dom_node());
        std::string identity = element ? std::string(element->get_tag_name()) : std::string("#anon");
        if (element) {
            if (const auto* classes = element->find_attribute("class")) {
                identity += " class='" + std::string(*classes) + "'";
            }
        }
        HB_LOG_INFO("[table-columns] CELL min-content=" << result << " content_right=" << content_right << " <"
                                                        << identity << "> children=" << m_children.size());
        // And the child that carries it: intrinsic_content_right is a max over
        // the children, so exactly one of them is the reason.
        for (const auto& child : m_children) {
            if (!child) continue;
            const float child_min = Metrics::intrinsic_width(*child, Metrics::IntrinsicSize::MinContent);
            if (child_min <= 2000.0f) continue;
            const auto* child_element = dynamic_cast<const DOM::Element*>(child->get_dom_node());
            HB_LOG_INFO("[table-columns]   culprit child min="
                        << child_min << " rect_w=" << child->get_rect().width << " <"
                        << (child_element ? std::string(child_element->get_tag_name()) : std::string("#anon"))
                        << "> inline=" << static_cast<bool>(child->Inline()));
        }
    }
    return result;
}

float RenderTableCell::measure_intrinsic_width(IGraphicsContext& context) {
    Metrics::ProbePassScope pass;
    // Memoized for the pass; see `measure_min_intrinsic_width` for why. The
    // rect width is still written on a hit: this function has always left it
    // behind as well as returning it, and a cache is not the place to change
    // what a function does.
    if (const auto cached = Metrics::cached_cell_intrinsic_width(*this, /*min_content=*/false)) {
        m_rect.width = *cached;
        return *cached;
    }
    const LayoutInput measure{{0.0f, 0.0f, kTableMeasureWidth, 0.0f}, SizeConstraint::MaxContent};
    begin_direct_layout_pass(measure);
    BlockBox::layout_impl(context, measure);

    const auto* style = get_computed_style();
    float padding_left = style ? style->padding.left : 0.0f;
    float padding_right = style ? style->padding.right : 0.0f;
    float border_left = style ? style->border_width.left : 0.0f;
    float border_right = style ? style->border_width.right : 0.0f;
    float inset_left = padding_left + border_left;
    float inset_right = padding_right + border_right;

    // Use the child's content width, not its rendered width: a display:block
    // child stretched to fill the measurement box would otherwise report
    // ~100000px and balloon this column (T-LAYOUT-TABLE-INTRINSIC-BLOCK-1).
    //
    // Shared with max_content_width and BlockBox's shrink-to-fit rather than
    // copied a third time. All three copies added the child's laid-out x, which
    // is a placement made against the measurement width — so a centred child
    // reported tens of thousands of pixels of content
    // (T-LAYOUT-AUTO-WIDTH-BALLOON-1). One cell measuring wrong is then summed
    // across the row, which is how a Wikipedia navbox reached 303014px.
    const Metrics::Insets measure_insets{inset_left, inset_right, 0.0f, 0.0f};
    const float content_right = Metrics::intrinsic_content_right(*this, measure_insets);

    float required_width = content_right + inset_right;
    float minimum_width = inset_left + inset_right;
    if (required_width < minimum_width) {
        required_width = minimum_width;
    }

    m_rect.width = required_width;
    Metrics::cache_cell_intrinsic_width(*this, /*min_content=*/false, required_width);
    return required_width;
}

void RenderTableCell::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const Rect& bounds = input.bounds;
    const SizeConstraint constraint = input.constraint;
    BlockBox::layout_impl(context, input);

    const auto* style = get_computed_style();
    if (!style || style->text_align == Css::ComputedStyle::TextAlign::Left) {
        return;
    }

    Metrics::Insets insets = Metrics::compute_insets(*this);
    float content_width = m_rect.width - insets.left - insets.right;
    if (content_width <= 0.0f) {
        return;
    }

    for (const auto& child : m_children) {
        if (!child || child->Inline()) {
            continue;
        }
        const auto* child_style = child->get_computed_style();
        if (child_style && child_style->float_type != Css::ComputedStyle::Float::None) {
            continue;
        }
        if (child_style && (child_style->margin_left_auto || child_style->margin_right_auto)) {
            continue;
        }
        float margin_left = child_style ? child_style->margin.left : 0.0f;
        float margin_right = child_style ? child_style->margin.right : 0.0f;
        float margin_box_width = child->get_rect().width + margin_left + margin_right;
        float free_space = content_width - margin_box_width;
        if (free_space < 0.0f) {
            free_space = 0.0f;
        }

        float margin_box_x = insets.left;
        if (style->text_align == Css::ComputedStyle::TextAlign::Center) {
            margin_box_x += free_space * 0.5f;
        } else if (style->text_align == Css::ComputedStyle::TextAlign::Right) {
            margin_box_x += free_space;
        }

        float child_x = margin_box_x + margin_left;
        child->set_rect({child_x, child->get_rect().y, child->get_rect().width, child->get_rect().height});
    }
}

void RenderTableCell::paint_self(IGraphicsContext& context, const Point& offset) const {
    BlockBox::paint_self(context, offset);
    log_table_seam_anomaly(*this);
    paint_table_cell_fallback_border(*this, context, offset);
}

}  // namespace Hummingbird::Layout
