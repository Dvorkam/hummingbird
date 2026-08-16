#include "layout/table/TableColumnLayout.h"

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>

#include "core/dom/Element.h"
#include "core/dom/ElementUtils.h"
#include "core/utils/Log.h"
#include "core/utils/ParseUtils.h"
#include "core/utils/StringUtils.h"
#include "html/HtmlAttributeNames.h"
#include "layout/RenderObject.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "layout/table/RenderTable.h"

namespace Hummingbird::Layout {

namespace {

struct ParsedWidth {
    float value;
    bool is_percent;
};

// Intrinsic (max-content) width probes lay a box out in an oversized ~100000px
// box (RenderTableCell::measure_intrinsic_width and friends). Any available width
// this large is a probe, not a real containing block — no real viewport is
// remotely this wide. A percentage width resolved against it would make the table
// fill the probe and balloon every ancestor's intrinsic width (HN's header cell
// holds a `<table width="100%">`, which drove the cell to ~67000px and shoved the
// logout link off-screen). Per CSS, a percentage width is treated as auto for
// max-content sizing, so we shrink to content instead.

std::optional<size_t> parse_span_value(std::string_view value) {
    auto parsed = Core::Utils::parse_long(value, Core::Utils::NumberParseMode::AllowTrailing);
    if (!parsed) {
        return std::nullopt;
    }
    if (*parsed < 1) {
        return 1U;
    }
    return static_cast<size_t>(*parsed);
}

std::optional<ParsedWidth> parse_width_value(std::string_view value) {
    std::string_view trimmed = Core::Utils::trim_ascii_whitespace(value);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    bool is_percent = false;
    if (trimmed.back() == '%') {
        is_percent = true;
        trimmed.remove_suffix(1);
        trimmed = Core::Utils::trim_ascii_whitespace(trimmed);
    }

    auto parsed = Core::Utils::parse_float(trimmed, Core::Utils::NumberParseMode::AllowTrailing);
    if (!parsed) {
        return std::nullopt;
    }
    if (*parsed < 0.0f) {
        *parsed = 0.0f;
    }
    return ParsedWidth{*parsed, is_percent};
}

float resolve_table_target_width(const DOM::Element& element, const Css::ComputedStyle* style, float available_width,
                                 SizeConstraint constraint) {
    if (style && style->width.has_value()) {
        if (style->width->has_percent) {
            // Resolved against the containing block, exactly as the `width="N%"`
            // ATTRIBUTE path below already did. This used to return the
            // percentage NUMBER as if it were pixels, so `width: 100%` asked for
            // a 100px table — which was invisible while the only thing target
            // width could do was GROW a table (a 100px target never grows a
            // wider one), and became a squeeze the moment it also became the
            // shrink ceiling. Wikipedia's navbox is `width: 100%`, and it
            // collapsed from 960px to its 341px min-content.
            if (is_intrinsic_measurement(constraint)) {
                return 0.0f;  // a percentage is auto during a probe: see below
            }
            return std::max(0.0f, available_width * (style->width->percent / 100.0f));
        }
        return std::max(0.0f, style->width->px);
    }
    auto attr = DOM::find_attribute_value(element, Hummingbird::Html::AttributeNames::Width);
    if (!attr) {
        return 0.0f;
    }
    auto parsed = parse_width_value(*attr);
    if (!parsed) {
        return 0.0f;
    }
    if (parsed->is_percent) {
        // A percentage is auto during an intrinsic pass, so the table shrinks to
        // content instead of filling the probe. This used to be inferred from
        // `available_width >= 20000` — the probe width detected by threshold;
        // the pass now says so directly.
        if (is_intrinsic_measurement(constraint)) {
            return 0.0f;
        }
        return std::max(0.0f, available_width * (parsed->value / 100.0f));
    }
    return parsed->value;
}

size_t count_cells(const RenderTableRow& row) {
    size_t count = 0;
    for (const auto& child : row.get_children()) {
        if (auto* cell = dynamic_cast<const RenderTableCell*>(child.get())) {
            count += table_cell_colspan(*cell);
        }
    }
    return count;
}

void collect_rows(const RenderObject& node, std::vector<RenderTableRow*>& rows) {
    for (const auto& child : node.get_children()) {
        if (auto* row = dynamic_cast<RenderTableRow*>(child.get())) {
            rows.push_back(row);
            continue;
        }
        if (auto* section = dynamic_cast<RenderTableSection*>(child.get())) {
            collect_rows(*section, rows);
        }
    }
}

float sum_widths(const std::vector<float>& widths) {
    return std::accumulate(widths.begin(), widths.end(), 0.0f);
}

std::optional<float> cell_width_percent_hint(const RenderTableCell& cell) {
    const auto* style = cell.get_computed_style();
    if (style && style->width.has_value() && style->width->has_percent) {
        return std::max(0.0f, style->width->percent);
    }

    auto* element = dynamic_cast<const DOM::Element*>(cell.get_dom_node());
    if (!element) {
        return std::nullopt;
    }
    auto attr = DOM::find_attribute_value(*element, Hummingbird::Html::AttributeNames::Width);
    if (!attr) {
        return std::nullopt;
    }
    auto parsed = parse_width_value(*attr);
    if (!parsed || !parsed->is_percent) {
        return std::nullopt;
    }
    return parsed->value;
}

struct ColumnWidthHints {
    std::vector<float> percent;
    std::vector<float> absolute;
};

std::optional<float> cell_width_absolute_hint(const RenderTableCell& cell) {
    const auto* style = cell.get_computed_style();
    Metrics::Insets insets = Metrics::compute_insets(style);
    if (style && style->width.has_value() && !style->width->has_percent) {
        float width = std::max(0.0f, style->width->px);
        return Metrics::resolve_border_box_width(style, width, insets);
    }

    auto* element = dynamic_cast<const DOM::Element*>(cell.get_dom_node());
    if (!element) {
        return std::nullopt;
    }
    auto attr = DOM::find_attribute_value(*element, Hummingbird::Html::AttributeNames::Width);
    if (!attr) {
        return std::nullopt;
    }
    auto parsed = parse_width_value(*attr);
    if (!parsed || parsed->is_percent) {
        return std::nullopt;
    }
    float width = std::max(0.0f, parsed->value);
    return Metrics::resolve_border_box_width(style, width, insets);
}

ColumnWidthHints collect_column_hints(const std::vector<RenderTableRow*>& rows, size_t column_count) {
    ColumnWidthHints hints{std::vector<float>(column_count, 0.0f), std::vector<float>(column_count, 0.0f)};
    for (auto* row : rows) {
        size_t col = 0;
        for (const auto& child : row->get_children()) {
            auto* cell = dynamic_cast<RenderTableCell*>(child.get());
            if (!cell) {
                continue;
            }
            size_t span = table_cell_colspan(*cell);
            if (span == 0) {
                span = 1;
            }
            if (span == 1 && col < hints.percent.size()) {
                if (auto hint = cell_width_percent_hint(*cell)) {
                    hints.percent[col] = std::max(hints.percent[col], *hint);
                }
                if (auto hint = cell_width_absolute_hint(*cell)) {
                    hints.absolute[col] = std::max(hints.absolute[col], *hint);
                }
            }
            col += span;
        }
    }
    return hints;
}

void apply_column_absolute_min_widths(std::vector<float>& column_widths,
                                      const std::vector<float>& column_absolute_hints) {
    if (column_widths.size() != column_absolute_hints.size()) {
        return;
    }
    for (size_t i = 0; i < column_widths.size(); ++i) {
        float hint = column_absolute_hints[i];
        if (hint <= 0.0f) {
            continue;
        }
        column_widths[i] = std::max(column_widths[i], hint);
    }
}

void apply_column_percent_min_widths(std::vector<float>& column_widths, const std::vector<float>& column_percent_hints,
                                     float target_width) {
    if (target_width <= 0.0f || column_widths.size() != column_percent_hints.size()) {
        return;
    }
    float hinted_total = 0.0f;
    for (float hint : column_percent_hints) {
        if (hint > 0.0f) {
            hinted_total += hint;
        }
    }
    float normalization = hinted_total > 100.0f ? (100.0f / hinted_total) : 1.0f;
    for (size_t i = 0; i < column_widths.size(); ++i) {
        float hint = column_percent_hints[i];
        if (hint <= 0.0f) {
            continue;
        }
        float min_width = target_width * ((hint * normalization) / 100.0f);
        column_widths[i] = std::max(column_widths[i], min_width);
    }
}

size_t compute_column_count(const std::vector<RenderTableRow*>& rows) {
    size_t column_count = 0;
    for (const auto* row : rows) {
        column_count = std::max(column_count, count_cells(*row));
    }
    return column_count;
}

void distribute_cell_width(std::vector<float>& column_widths, size_t col, size_t span, float width) {
    if (column_widths.empty() || col >= column_widths.size() || span == 0) {
        return;
    }
    size_t limit = std::min(column_widths.size(), col + span);
    float current_width = 0.0f;
    for (size_t i = col; i < limit; ++i) {
        current_width += column_widths[i];
    }
    if (width <= current_width) {
        return;
    }
    float extra = width - current_width;
    float per_column = extra / static_cast<float>(limit - col);
    for (size_t i = col; i < limit; ++i) {
        column_widths[i] += per_column;
    }
}

struct ColumnIntrinsics {
    std::vector<float> min;
    std::vector<float> max;
};

// Both intrinsic widths, measured together. The MIN pass runs first and the MAX
// pass second on purpose: each measurement lays the cell's subtree out at its
// own probe width, so whichever runs last is the state the boxes are left in,
// and everything downstream (including the caller's own layout) expects the
// max-content one it always had.
ColumnIntrinsics compute_column_intrinsics(IGraphicsContext& context, const std::vector<RenderTableRow*>& rows,
                                           size_t column_count) {
    ColumnIntrinsics intrinsics{std::vector<float>(column_count, 0.0f), std::vector<float>(column_count, 0.0f)};
    for (auto* row : rows) {
        size_t col = 0;
        for (const auto& child : row->get_children()) {
            auto* cell = dynamic_cast<RenderTableCell*>(child.get());
            if (!cell) {
                continue;
            }
            size_t span = table_cell_colspan(*cell);
            if (span == 0) {
                span = 1;
            }
            const float min_width = cell->measure_min_intrinsic_width(context);
            const float max_width = cell->measure_intrinsic_width(context);
            distribute_cell_width(intrinsics.min, col, span, min_width);
            distribute_cell_width(intrinsics.max, col, span, max_width);
            col += span;
        }
    }
    return intrinsics;
}

// CSS 2.1 §17.5.2.2: when the max-content sum does not fit, each column lands
// between its min-content and max-content width, sharing the available space in
// proportion to how much it wanted beyond its minimum.
//
// Without this the table simply kept its max-content widths — there was no
// shrink path at all — which is how a Wikipedia navbox holding one long
// unwrappable line laid out 125000px wide inside a 1000px viewport
// (T-LAYOUT-TABLE-NO-SHRINK-1).
float shrink_columns_to_fit(std::vector<float>& column_widths, const std::vector<float>& column_min_widths,
                            float content_width, float target_width) {
    if (column_widths.empty() || target_width <= 0.0f || content_width <= target_width) {
        return content_width;
    }
    if (column_min_widths.size() != column_widths.size()) {
        return content_width;
    }

    const float total_min = sum_widths(column_min_widths);
    if (total_min >= target_width) {
        // Even at their narrowest the columns do not fit. Use the minimums and
        // let the table overflow: squeezing below min-content would not make it
        // fit either, it would only push the text outside its own cells.
        column_widths = column_min_widths;
        return total_min;
    }

    const float flexible = content_width - total_min;  // > 0: content_width > target_width >= total_min
    const float budget = target_width - total_min;
    for (size_t i = 0; i < column_widths.size(); ++i) {
        const float want = std::max(0.0f, column_widths[i] - column_min_widths[i]);
        column_widths[i] = column_min_widths[i] + (flexible > 0.0f ? want * (budget / flexible) : 0.0f);
    }
    return target_width;
}

float apply_target_width(std::vector<float>& column_widths, const std::vector<float>& column_percent_hints,
                         float content_width, float target_width) {
    if (target_width <= 0.0f || target_width <= content_width) {
        return content_width;
    }
    if (!column_widths.empty()) {
        std::vector<float> weights(column_widths.size(), 1.0f);
        if (column_percent_hints.size() == column_widths.size()) {
            float hinted_total = 0.0f;
            size_t unhinted_count = 0;
            for (float hint : column_percent_hints) {
                if (hint > 0.0f) {
                    hinted_total += hint;
                } else {
                    ++unhinted_count;
                }
            }
            if (hinted_total > 0.0f) {
                float remainder = std::max(0.0f, 100.0f - hinted_total);
                float unhinted_weight = unhinted_count > 0 ? (remainder / static_cast<float>(unhinted_count)) : 0.0f;
                for (size_t i = 0; i < weights.size(); ++i) {
                    weights[i] = column_percent_hints[i] > 0.0f ? column_percent_hints[i] : unhinted_weight;
                }
            }
        }
        float total_weight = sum_widths(weights);
        if (total_weight <= 0.0f) {
            std::fill(weights.begin(), weights.end(), 1.0f);
            total_weight = static_cast<float>(weights.size());
        }
        float extra = target_width - content_width;
        for (size_t i = 0; i < column_widths.size(); ++i) {
            column_widths[i] += extra * (weights[i] / total_weight);
        }
    }
    return target_width;
}

}  // namespace

size_t table_cell_colspan(const RenderTableCell& cell) {
    auto* element = dynamic_cast<const DOM::Element*>(cell.get_dom_node());
    if (!element) {
        return 1;
    }
    auto attr = DOM::find_attribute_value(*element, Hummingbird::Html::AttributeNames::ColSpan);
    if (!attr) {
        return 1;
    }
    auto parsed = parse_span_value(*attr);
    return parsed.value_or(1);
}

TableColumnLayoutResult compute_table_column_layout(RenderTable& table, IGraphicsContext& context,
                                                    float available_width, SizeConstraint constraint) {
    const auto* style = table.get_computed_style();
    auto* element = static_cast<const DOM::Element*>(table.get_dom_node());

    std::vector<RenderTableRow*> rows;
    collect_rows(table, rows);
    size_t column_count = compute_column_count(rows);
    auto intrinsics = compute_column_intrinsics(context, rows, column_count);
    auto column_widths = std::move(intrinsics.max);
    auto column_hints = collect_column_hints(rows, column_count);
    float target_width = resolve_table_target_width(*element, style, available_width, constraint);
    apply_column_absolute_min_widths(column_widths, column_hints.absolute);
    apply_column_percent_min_widths(column_widths, column_hints.percent, target_width);
    // An author's `width="180"` is a floor on the SHRINK too, not only on the
    // grow. A column may be squeezed to its min-content, but not below a width
    // the page asked for — otherwise fitting the table silently overrides the
    // author, which is a different wrong answer than overflowing.
    apply_column_absolute_min_widths(intrinsics.min, column_hints.absolute);
    // PERCENTAGES ARE DELIBERATELY NOT FLOORS. A percentage column width is a
    // proportional preference, not a promise, and treating it as a hard minimum
    // guarantees overflow the moment any other column needs room: Wikipedia's
    // navbox list cell is `width: 100%`, so its floor became ~99% of the table
    // and the group column's 84px min-content pushed the total past the target.
    // The shrink then saw min > target, concluded it could not fit, and used the
    // minimums — overflowing the page by exactly that excess.
    //
    // As a grow weight (apply_target_width, above) the percentage still does its
    // job; it just may not force a table wider than its container.
    float content_width = sum_widths(column_widths);
    // Grow to the target if there is room, shrink toward min-content if there is
    // not. Only one of the two can apply, and each returns `content_width`
    // unchanged when it does not.
    content_width = apply_target_width(column_widths, column_hints.percent, content_width, target_width);

    // The GROW target and the SHRINK ceiling are different quantities, which is
    // why this is not simply `target_width` again. An auto-width table has no
    // grow target — it must not stretch to fill its container — but it still may
    // not exceed the space available: CSS makes its used width
    // max(min-content, min(max-content, available)).
    //
    // No ceiling during an intrinsic pass: `available_width` is then a ~100000px
    // probe, and a max-content measurement must report the real max-content so
    // the ancestor asking the question gets a true answer.
    // Column-plan tracing (HB_DEBUG_TABLE_COLUMNS). Every table width bug in this
    // family presented as a wrong FINAL number with its cause several steps
    // back — a min that was too large, a target resolved against the wrong
    // basis, a hint applied as a floor. Printing the whole plan turns a
    // guess-and-rebuild loop into one page load.
    static const bool trace = std::getenv("HB_DEBUG_TABLE_COLUMNS") != nullptr;

    const float fit_ceiling =
        is_intrinsic_measurement(constraint) ? 0.0f : (target_width > 0.0f ? target_width : available_width);
    content_width = shrink_columns_to_fit(column_widths, intrinsics.min, content_width, fit_ceiling);

    if (trace) {
        std::string columns;
        for (size_t i = 0; i < column_widths.size(); ++i) {
            columns += " [" + std::to_string(i) + "] min=" + std::to_string(intrinsics.min[i]) +
                       " final=" + std::to_string(column_widths[i]);
            if (i < column_hints.percent.size() && column_hints.percent[i] > 0.0f) {
                columns += " pct=" + std::to_string(column_hints.percent[i]);
            }
            if (i < column_hints.absolute.size() && column_hints.absolute[i] > 0.0f) {
                columns += " abs=" + std::to_string(column_hints.absolute[i]);
            }
        }
        HB_LOG_INFO("[table-columns] cols=" << column_widths.size() << " avail=" << available_width
                                            << " target=" << target_width << " ceiling=" << fit_ceiling
                                            << " content=" << content_width << columns);
    }
    return {std::move(column_widths), content_width};
}

}  // namespace Hummingbird::Layout
