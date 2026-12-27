#include "layout/flow/InlineBox.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "layout/flow/FlowLayoutUtils.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/flow/inline/InlineRef.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/flow/inline/InlineVerticalAlignUtils.h"
#include "layout/geometry/PositioningUtils.h"
#include "layout/geometry/metrics/InlineBaselineUtils.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"
#include "style/types/ComputedStyle.h"

namespace Hummingbird::Layout {

namespace {
bool has_insets(const Css::ComputedStyle* style) {
    Metrics::Insets insets = Metrics::compute_insets(style);
    if (insets.left > 0.0f || insets.right > 0.0f || insets.top > 0.0f || insets.bottom > 0.0f) {
        return true;
    }
    // A percentage padding is an inset too, and `compute_insets(style)` can only
    // see the px half -- a style on its own has no containing block to resolve
    // the other against. Without this a `<span style="padding-left: 25%">` was
    // not atomic, so nothing ever measured its padding and it laid out as bare
    // text hard against the word before it.
    return style && style->has_percent_padding;
}

}  // namespace

void InlineBox::reset_inline_layout() {
    m_inline_atomic = false;
    m_inline_measured_width = 0.0f;
    m_inline_measured_height = 0.0f;
    m_inline_margins = {};
}

void InlineBox::measure_inline(IGraphicsContext& context, const InlineMeasureContext& measure) {
    const auto* style = get_computed_style();

    if (has_insets(style)) {
        m_inline_atomic = true;
        // Same helper as InlineBlockBox, so the two atomic-inline measurements
        // cannot drift apart. This path is NOT known to have produced the stale
        // descendants that motivated the second pass — `layout_impl` below sets
        // `m_rect.width` from its own content cursor rather than stretching to
        // the bounds, so an inline's measured width does not carry the probe in
        // the first place (pinned by AnInlineWithInsetsDoesNotCarryTheProbe).
        // It goes through the shared path anyway: the cost is one layout of a
        // subtree that is inline by construction, and the alternative is two
        // spellings of the same operation, which is how the alignment rule came
        // to be fixed in one of them and not the other.
        const auto measured =
            InlineLayout::measure_atomic_inline(context, *this, measure.percent_basis, measure.percent_height_basis);
        m_inline_measured_width = measured.width;
        m_inline_measured_height = measured.height;
        // Horizontal only: "vertical margins will not have any effect on
        // non-replaced inline elements" (CSS 2.1 §8.3).
        m_inline_margins = InlineLayout::resolve_atomic_inline_margins(style, measure);
        m_inline_margins.top = 0.0f;
        m_inline_margins.bottom = 0.0f;
        return;
    }

    // A non-atomic inline establishes no containing block of its own — its
    // children resolve percentages against the same block this box does — so the
    // measurement context passes straight through.
    m_inline_atomic = false;
    for (auto& child : m_children) {
        if (Positioning::is_out_of_flow(child->get_computed_style())) {
            continue;
        }
        if (auto p = child->Inline()) {
            p.get().reset_inline_layout();
            p.get().measure_inline(context, measure);
        }
    }
}

void InlineBox::collect_inline_runs(IGraphicsContext& context, std::vector<InlineRun>& runs) {
    if (m_inline_atomic) {
        const auto* style = get_computed_style();
        Metrics::Insets insets = Metrics::compute_insets(*this);
        const float ascent = InlineBaselineUtils::resolve_atomic_inline_ascent(
            context, style, insets, m_inline_measured_height, !m_children.empty());
        runs.push_back(InlineLayout::make_atomic_inline_run(*this, m_inline_measured_width, m_inline_measured_height,
                                                            ascent, m_inline_margins));
        return;
    }

    // `white-space: nowrap` on THIS inline forbids a break inside it. The line
    // builder sees a flat list of runs and cannot know which of them came from
    // the same nowrap span, so mark them: every run this box contributes except
    // the first has no wrap opportunity before it. The first one keeps its
    // opportunity, because a break BEFORE the span is still allowed — nowrap
    // stops the span being torn apart, not moved.
    //
    // The block's `white-space` was already honoured through the wrap-width
    // sentinel; an inline's was honoured nowhere, so a nowrap span's children
    // were broken apart like any others (T-LAYOUT-INLINE-NOWRAP-1).
    const auto* style = get_computed_style();
    const bool nowrap = style && style->whitespace == Css::ComputedStyle::WhiteSpace::NoWrap;
    const size_t first_run = runs.size();

    for (auto& child : m_children) {
        if (Positioning::is_out_of_flow(child->get_computed_style())) {
            InlineLayout::append_static_position_run(*child, runs);
            continue;
        }
        if (auto p = child->Inline()) {
            p.get().collect_inline_runs(context, runs);
        }
    }

    if (nowrap) {
        for (size_t i = first_run + 1; i < runs.size(); ++i) {
            runs[i].no_break_before = true;
        }
    }
}

void InlineBox::apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) {
    if (!m_inline_atomic || index != 0) {
        return;
    }
    m_rect = InlineLayout::atomic_inline_border_box(fragment, run);
}

void InlineBox::finalize_inline_layout() {
    if (m_inline_atomic) {
        return;
    }

    if (m_children.empty()) {
        m_rect = {};
        return;
    }

    bool has_bounds = false;
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;

    for (const auto& child : m_children) {
        if (Positioning::is_out_of_flow(child->get_computed_style())) {
            continue;
        }
        if (auto p = child->Inline()) {
            p.get().finalize_inline_layout();
        }
        const auto& rect = child->get_rect();
        if (!has_bounds) {
            min_x = rect.x;
            min_y = rect.y;
            max_x = rect.x + rect.width;
            max_y = rect.y + rect.height;
            has_bounds = true;
            continue;
        }
        min_x = std::min(min_x, rect.x);
        min_y = std::min(min_y, rect.y);
        max_x = std::max(max_x, rect.x + rect.width);
        max_y = std::max(max_y, rect.y + rect.height);
    }

    if (!has_bounds) {
        // A wrapper containing only placeholders still needs an origin, so
        // its children's formatting-context coordinates can become local.
        const auto anchor = m_children.front()->static_position();
        min_x = max_x = anchor.x;
        min_y = max_y = anchor.y;
    }

    m_rect.x = min_x;
    m_rect.y = min_y;
    m_rect.width = max_x - min_x;
    m_rect.height = max_y - min_y;

    for (auto& child : m_children) {
        if (Positioning::is_out_of_flow(child->get_computed_style())) {
            const auto anchor = child->static_position();
            child->set_static_position({anchor.x - min_x, anchor.y - min_y});
            continue;
        }
        if (auto p = child->Inline()) {
            p.get().offset_inline_layout(-min_x, -min_y);
        }
    }
}

void InlineBox::layout_impl(IGraphicsContext& context, const LayoutInput& input) {
    const SizeConstraint constraint = input.constraint;
    const auto* style = get_computed_style();
    Metrics::BoxMetrics metrics = Metrics::compute_box_metrics(*this, input, m_rect, Metrics::BoxWidthPolicy::Ignore);
    float cursor_x = metrics.insets.left;
    float cursor_y = metrics.insets.top;
    float line_height = 0.0f;

    for (auto& child : m_children) {
        if (FlowLayout::record_static_position(*child, {metrics.insets.left, cursor_y})) {
            continue;
        }
        const auto* child_style = child->get_computed_style();
        FlowLayout::ChildMargins margins =
            FlowLayout::compute_child_margins(child_style, false, input.percent_basis.value_or(0.0f), constraint);

        float child_x = cursor_x + margins.left;
        float child_y = cursor_y + margins.top;
        float available_width = metrics.content_width - (child_x - metrics.insets.left);
        Rect child_bounds{child_x, child_y, available_width, 0.0f};
        // An inline box establishes no containing block, whatever `m_inline_atomic`
        // says -- that flag means "measured as one unit", not "is a block
        // container" -- so its children resolve against the same block it does.
        // Passing nothing dropped a percentage padding on any span nested inside
        // an inset-bearing one.
        child->layout(context, {child_bounds, constraint, input.percent_basis, input.percent_height_basis});

        float child_height = child->get_rect().height + margins.top + margins.bottom;
        line_height = std::max(line_height, child_height);

        // A BLOCK-level child stretched to fill whatever it was given, and what
        // it was given is `metrics.content_width` — which during a measurement
        // pass is the ~100000px probe. Adding its rect width to the cursor makes
        // this inline box report the probe as its OWN width, and
        // `Metrics::intrinsic_width` then trusts that number because the box is
        // inline ("inline content does not stretch at the measurement width").
        // The assumption is true of text and of atomic inlines; it is false the
        // moment an inline has a block-level child.
        //
        // That is how a Wikipedia `<td class='infobox-data'>` came to report a
        // min-content of 100079: its single `<span>` measured 100060
        // (T-LAYOUT-TABLE-PROBE-WIDTH-1). The table then grew past its declared
        // `width: 368px` to 100238 and, being floated right, landed at
        // x = -99278 — the "exploding leftward" the user saw.
        //
        // `BlockBox` already solved exactly this in `intrinsic_content_right`:
        // derive a block child's width from its content rather than from the
        // box it was stretched into.
        const float child_width = static_cast<bool>(child->Inline())
                                      ? child->get_rect().width
                                      : Metrics::intrinsic_width(*child, Metrics::IntrinsicSize::MaxContent);
        cursor_x = child_x + child_width + margins.right;
    }

    m_rect.width = cursor_x + metrics.insets.right;
    m_rect.height = cursor_y + line_height + metrics.insets.bottom;
}

}  // namespace Hummingbird::Layout
