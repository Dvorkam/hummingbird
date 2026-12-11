#include "layout/flow/inline/InlineLayoutUtils.h"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "core/dom/Element.h"
#include "core/utils/Log.h"
#include "layout/RenderObject.h"
#include "layout/flow/FlowLayoutUtils.h"
#include "layout/flow/InlineLineBuilder.h"
#include "layout/flow/TextMeasurer.h"
#include "layout/flow/TextOverflowUtils.h"
#include "layout/flow/TextStyleUtils.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineRef.h"
#include "layout/flow/inline/InlineVerticalAlignUtils.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/PositionPredicates.h"
#include "layout/geometry/metrics/IntrinsicProbe.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"

namespace Hummingbird {
class IGraphicsContext;
}  // namespace Hummingbird

namespace Hummingbird::Layout::InlineLayout {

namespace {

// `HB_DEBUG_LINE_BREAKS=<text>`: print how the line builder broke every inline
// group whose runs contain `<text>`, one line per line box, each run with its
// width and a space run shown as `·`. `1` traces every group, which on a real
// page is thousands of lines.
//
// Added for T-TEXT-WRAP-LEADING-SPACE-1, where the question was "where did the
// builder break, and which run started the next line" on one paragraph of a
// live article. Guessing at that from a screenshot is how a NBSP got suspected
// for a defect it had nothing to do with.
const std::string& line_break_trace_filter() {
    static const std::string filter = [] {
        const char* value = std::getenv("HB_DEBUG_LINE_BREAKS");
        return value ? std::string(value) : std::string{};
    }();
    return filter;
}

// A run as the trace prints it: its text, a space as `·`, and a run with no
// text (an atomic inline or a static-position placeholder) as its element and
// class with the horizontal margins its style asks for, because a gap between
// two boxes is one of those two numbers. The filter matches this form too, so
// `HB_DEBUG_LINE_BREAKS=c_jF` finds the line an inline-block sits on.
std::string describe_run_for_trace(const InlineRun& run) {
    if (run.text == " ") {
        return "\xC2\xB7";  // U+00B7 MIDDLE DOT
    }
    if (!run.text.empty() || !run.owner) {
        return run.text;
    }
    std::ostringstream out;
    const auto* element = dynamic_cast<const DOM::Element*>(run.owner->get_dom_node());
    out << "<" << (element ? std::string(element->get_tag_name()) : std::string("anonymous"));
    if (element) {
        if (const auto* classes = element->find_attribute("class")) {
            out << "." << *classes;
        }
    }
    if (const auto* style = run.owner->get_computed_style()) {
        out << " margin-l/r=" << style->margin.left << "/" << style->margin.right;
    }
    out << ">";
    return out.str();
}

void trace_line_breaks_if_enabled(const std::vector<InlineLine>& lines, const std::vector<InlineRun>& runs,
                                  const GroupLayoutContext& layout) {
    const std::string& filter = line_break_trace_filter();
    if (filter.empty()) {
        return;
    }
    std::vector<std::string> described;
    described.reserve(runs.size());
    std::string joined;
    for (const auto& run : runs) {
        described.push_back(describe_run_for_trace(run));
        joined += run.text.empty() ? described.back() : run.text;
    }
    if (filter != "1" && joined.find(filter) == std::string::npos) {
        return;
    }
    HB_LOG_INFO("[line-break] group of " << runs.size() << " runs, wrap_width=" << layout.wrap_width
                                         << " start_x=" << layout.start_x << ", " << lines.size() << " line(s)");
    for (size_t index = 0; index < lines.size(); ++index) {
        std::ostringstream out;
        out << "[line-break]   line " << index << ":";
        float end = 0.0f;
        for (const auto& fragment : lines[index].fragments) {
            out << " |" << described[fragment.run_index] << "|" << fragment.rect.width << "@" << fragment.rect.x;
            end = std::max(end, fragment.rect.x + fragment.rect.width);
        }
        out << "  end=" << end;
        // A removed space keeps a zero-width fragment, which is not a defect.
        const auto& fragments = lines[index].fragments;
        if (!fragments.empty() && runs[fragments.front().run_index].collapsible_space &&
            fragments.front().rect.width > 0.0f) {
            out << "  <- STARTS WITH A COLLAPSIBLE SPACE";
        }
        HB_LOG_INFO(out.str());
    }
}

// The truncation itself is `TextOverflowUtils::ellipsize_text_to_width`, shared
// with `TextBox`'s own nowrap path. This file used to carry a second copy that
// appended one BYTE at a time, so a cut landing inside a multi-byte character
// painted half of it -- invalid UTF-8 -- in front of the "..."
// (AnInlineEllipsisNeverSplitsAMultiByteCharacter). It also counted letter
// spacing per byte. Widths come from `TextMeasurer`, which is what measured the
// runs being truncated in the first place.
void apply_ellipsis_to_first_line(IGraphicsContext& context, std::vector<InlineLine>& lines,
                                  std::vector<InlineRun>& runs, float content_width) {
    if (lines.empty() || content_width <= 0.0f) {
        return;
    }
    auto& line = lines.front();
    if (line.fragments.empty()) {
        return;
    }
    float used = 0.0f;
    std::vector<InlineFragment> kept;
    kept.reserve(line.fragments.size());

    for (const auto& fragment : line.fragments) {
        if (used + fragment.rect.width <= content_width) {
            kept.push_back(fragment);
            used += fragment.rect.width;
            continue;
        }

        if (fragment.run_index < runs.size()) {
            InlineRun& mutable_run = runs[fragment.run_index];
            const auto* run_style = mutable_run.owner ? mutable_run.owner->get_computed_style() : nullptr;
            TextStyle text_style = TextStyleUtils::build_text_style(run_style);
            float letter_spacing = run_style ? run_style->letter_spacing : 0.0f;
            std::string truncated = TextOverflowUtils::ellipsize_text_to_width(context, mutable_run.text, text_style,
                                                                               letter_spacing, content_width - used);
            float truncated_width = TextMeasurer(context, text_style, letter_spacing).measure(truncated);
            if (!truncated.empty() && truncated_width > 0.0f) {
                mutable_run.text = truncated;
                mutable_run.width = truncated_width;
                InlineFragment truncated_fragment = fragment;
                truncated_fragment.rect.width = truncated_width;
                kept.push_back(truncated_fragment);
            }
        }
        break;
    }

    line.fragments = std::move(kept);
}

}  // namespace

void append_static_position_run(RenderObject& box, std::vector<InlineRun>& runs) {
    InlineRun run;
    run.owner = &box;
    run.static_position = true;
    run.no_break_before = true;
    runs.push_back(std::move(run));
}

AtomicInlineMargins resolve_atomic_inline_margins(const Css::ComputedStyle* style,
                                                  const InlineMeasureContext& measure) {
    // The block path's own resolution, so a percentage margin means the same
    // thing on a block and on an inline-block. No basis means an intrinsic
    // pass, where a percentage of an indefinite width contributes nothing.
    const FlowLayout::ChildMargins used = FlowLayout::compute_child_margins(
        style, /*allow_auto=*/false, measure.percent_basis.value_or(0.0f),
        measure.percent_basis ? SizeConstraint::Definite : SizeConstraint::MaxContent);
    return {used.left, used.right, used.top, used.bottom};
}

InlineRun make_atomic_inline_run(RenderObject& owner, float width, float height, float ascent,
                                 const AtomicInlineMargins& margins) {
    InlineRun run;
    run.owner = &owner;
    run.local_index = 0;
    run.atomic_border_box = {margins.left, margins.top, width, height};
    run.width = std::max(0.0f, margins.left + width + margins.right);
    run.height = std::max(0.0f, margins.top + height + margins.bottom);
    const bool sits_on_its_bottom_edge = ascent >= height;
    run.ascent = sits_on_its_bottom_edge ? run.height : std::min(run.height, margins.top + ascent);
    run.vertical_align = resolve_inline_vertical_align(owner.get_computed_style());
    return run;
}

Rect atomic_inline_border_box(const InlineFragment& fragment, const InlineRun& run) {
    return {fragment.rect.x + run.atomic_border_box.x, fragment.rect.y + run.atomic_border_box.y,
            run.atomic_border_box.width, run.atomic_border_box.height};
}

AtomicInlineSize measure_atomic_inline(IGraphicsContext& context, RenderObject& box, std::optional<float> percent_basis,
                                       std::optional<float> percent_height_basis) {
    // Shrink-to-fit measures at an oversized probe and then lays the subtree out
    // again at the width it chose, so the descendants agree with the box they
    // are inside.
    //
    // Only a BLOCK-LEVEL child needs that second pass. A block child stretches
    // to fill whatever it is given, so after the probe it is ~100000px wide and
    // stale. An inline-level child sizes to its own content and is already
    // correct - and if it is itself an atomic inline, it ran this same function
    // and handled its own subtree.
    //
    // That distinction is not a micro-optimisation, it is the difference
    // between linear and EXPONENTIAL. Re-laying out unconditionally means each
    // nested atomic redoes both passes of every atomic inside it, so the cost
    // doubles per nesting level: measured at 0.03ms for depth 4 and 29ms for
    // depth 14, and it took lemonde.fr's worst layout pass from 781ms to 2002ms.
    // Nested inline-blocks are ordinary markup - nav items, badges, cards - so
    // this is not a pathological case.
    //
    // Structural, so it is known BEFORE the probe runs, which is what lets the
    // probe tell its descendants whether their own geometry is scratch work.
    const bool has_block_child = [&] {
        for (const auto& child : box.get_children()) {
            if (child && !child->Inline()) {
                return true;
            }
        }
        return false;
    }();
    // If an ancestor is already going to lay this subtree out again, the second
    // pass here would be tidying geometry that ancestor is about to overwrite.
    // That waste was the other half of the doubling: the block-child guard above
    // removed the second pass at the leaves, while a measuring ancestor kept
    // paying for it at every level above (T-PERF-LAYOUT-CALL-MULTIPLIER-1).
    // Percentage padding needs that second pass too, whatever the children are.
    // The probe resolves it to zero -- correctly, it has no containing block --
    // so without a definite pass an `inline-block` with `padding-left: 50%` ends
    // up with no padding at all, which is what shipped. Boxes with a percentage
    // padding are rare, so this widens the exponential case above by very
    // little, and the pass is still skipped when an ancestor promises to redo it.
    //
    // A percentage HEIGHT is in the same position and reaches this the same way:
    // the probe has no containing block, so `height: 50%` on an `inline-block`
    // resolves to nothing unless a definite pass follows (story 10.4.2). Either
    // basis being available is enough to make the pass worth running, because
    // the flag says only that SOMETHING under here needs a real containing block.
    //
    // And so does a percentage on the box's OWN width, min-width or max-width.
    // The probe measures with no containing block, so `width: 100%` falls back
    // to the content width there -- correctly -- and without a definite pass the
    // box kept it: a text input or button asked to be `width: 100%` of its block
    // stayed as wide as its placeholder, and seznam.cz's search field was a
    // 54px stub (T-LAYOUT-INPUT-PERCENT-SIZE-1, T-LAYOUT-ATOMIC-INLINE-PERCENT-
    // BASIS-1). Only the box's own declarations, not its subtree's: a
    // descendant's percentage resolves against THIS box, whose width the
    // definite pass is what decides.
    const auto* box_style = box.get_computed_style();
    const auto is_percent = [](const std::optional<Css::ComputedStyle::LengthValue>& length) {
        return length.has_value() && length->has_percent;
    };
    const bool own_percent_width = box_style && (is_percent(box_style->width) || is_percent(box_style->min_width) ||
                                                 is_percent(box_style->max_width));
    const bool needs_containing_block =
        (percent_basis.has_value() && (own_percent_width || box.subtree_needs_definite_width())) ||
        (percent_height_basis.has_value() && box.subtree_needs_definite_height());
    // And so does a box whose own `max-width` may clamp an auto width. The probe
    // lays the content out UNCLAMPED, since a max-content measurement must not
    // wrap at the box's own limit (`compute_box_metrics_with_insets`), so when
    // the limit bites, the content sits on one line wider than the box and has
    // to be laid out again at the width the clamp chose.
    const bool own_max_width_may_clamp = box_style && !box_style->width.has_value() &&
                                         box_style->max_width.has_value() && !box_style->max_width->has_percent;
    const bool definite_pass_follows =
        (has_block_child || needs_containing_block || own_max_width_may_clamp) && !Metrics::geometry_is_provisional();

    Metrics::ProbeResult probe;
    {
        // Everything measured inside is scratch work exactly when this box is
        // about to redo it.
        Metrics::ProvisionalGeometryScope provisional(definite_pass_follows);
        // Shared with FlexBox's flex-basis and cross-size measurements, which
        // were the same probe under a different constant, and cached for the
        // pass so an ancestor that measures this box and then lays it out again
        // pays for the subtree ONCE instead of once per ancestor.
        probe = Metrics::probe_max_content(context, box);
    }

    if (definite_pass_follows) {
        // The probe measured this box with its percentage padding at zero, which
        // is right for an intrinsic pass and leaves `probe.width` describing the
        // CONTENT alone. The definite pass has a containing block, so the
        // padding now has a number and the box is that much wider: an
        // `inline-block` with `padding-left: 50%` in a 400px block is 200px of
        // padding plus whatever its content came to.
        const float percent_padding = percent_basis ? Metrics::percent_padding_inline(box_style, *percent_basis) : 0.0f;
        // The containing block is stated as the basis, NOT the shrunk width in
        // the bounds: a `width: 50%` inline-block is half of the block it sits
        // in, and resolving it against its own content gave 8px for "hi"
        // (T-LAYOUT-PERCENT-WIDTH-BASIS-1). Absent while an ancestor is still
        // measuring, and then a percentage width does not apply at all.
        box.layout(context, {Rect{0.0f, 0.0f, probe.width + percent_padding, 0.0f}, SizeConstraint::Definite,
                             percent_basis, percent_height_basis});
        // Read the size AFTER the definite pass, not from the probe. They
        // normally agree - the used width IS the max-content width, so nothing
        // re-wraps - but if they ever disagree the definite pass is the one that
        // describes the box being painted.
        return {box.get_rect().width, box.get_rect().height};
    }

    if (has_block_child) {
        // A tidy-up was owed and skipped, on the strength of an ancestor's
        // promise to lay this subtree out again.
        box.note_skipped_pass(RenderObject::SkippedPass::AtomicInlineTidyUp);
    }

    // No second pass ran, so the rect may still hold what an earlier measurement
    // of this same box left behind. State the probe's answer rather than
    // trusting it to be there.
    const Rect& rect = box.get_rect();
    box.set_rect({rect.x, rect.y, probe.width, probe.height});
    return {probe.width, probe.height};
}

void measure_inline_participants(IGraphicsContext& context, std::vector<std::unique_ptr<RenderObject>>& children,
                                 size_t& i, const InlineMeasureContext& measure) {
    while (i < children.size()) {
        if (Positioning::is_out_of_flow(children[i]->get_computed_style())) {
            ++i;
            continue;
        }
        auto inl = children[i]->Inline();
        if (!inl) break;

        inl.get().reset_inline_layout();
        inl.get().measure_inline(context, measure);
        ++i;
    }
}

void collect_inline_runs(IGraphicsContext& context, std::vector<std::unique_ptr<RenderObject>>& children, size_t& i,
                         std::vector<InlineRun>& runs) {
    while (i < children.size()) {
        if (Positioning::is_out_of_flow(children[i]->get_computed_style())) {
            append_static_position_run(*children[i], runs);
            ++i;
            continue;
        }
        auto inl = children[i]->Inline();
        if (!inl) break;

        inl.get().collect_inline_runs(context, runs);
        ++i;
    }
}

InlineLayoutResult layout_inline_group(IGraphicsContext& context, std::vector<std::unique_ptr<RenderObject>>& children,
                                       size_t& i, const GroupLayoutContext& layout) {
    InlineLayoutResult result;
    InlineLineBuilder builder;
    std::vector<InlineRun> runs;
    size_t group_start = i;
    size_t group_end = i;

    measure_inline_participants(context, children, group_end, layout.measure);
    i = group_start;
    collect_inline_runs(context, children, i, runs);

    if (runs.empty()) {
        return result;
    }

    for (const auto& run : runs) {
        builder.add_run(run);
    }

    auto lines = builder.layout(layout.wrap_width, layout.start_x);
    if (lines.empty()) {
        return result;
    }
    trace_line_breaks_if_enabled(lines, runs, layout);

    if (layout.no_wrap && layout.text_overflow_ellipsis) {
        apply_ellipsis_to_first_line(context, lines, runs, layout.content_width);
    }

    align_inline_lines(lines, layout.content_width, layout.align);
    result = apply_inline_fragments(lines, runs, layout.base_x, layout.base_y, layout.capture_fragments);

    for (size_t j = group_start; j < group_end; ++j) {
        if (auto inl = children[j]->Inline()) {
            inl.get().finalize_inline_layout();
        }
    }

    return result;
}

void align_inline_lines(std::vector<InlineLine>& lines, float available_width, Css::ComputedStyle::TextAlign align) {
    if (align == Css::ComputedStyle::TextAlign::Left || available_width <= 0.0f) {
        return;
    }

    for (auto& line : lines) {
        if (line.fragments.empty()) {
            continue;
        }
        float min_x = line.fragments.front().rect.x;
        float max_x = line.fragments.front().rect.x + line.fragments.front().rect.width;
        for (const auto& fragment : line.fragments) {
            min_x = std::min(min_x, fragment.rect.x);
            max_x = std::max(max_x, fragment.rect.x + fragment.rect.width);
        }
        float line_width = max_x - min_x;
        if (line_width <= 0.0f || line_width >= available_width) {
            continue;
        }

        float desired_start = 0.0f;
        if (align == Css::ComputedStyle::TextAlign::Center) {
            desired_start = (available_width - line_width) * 0.5f;
        } else if (align == Css::ComputedStyle::TextAlign::Right) {
            desired_start = available_width - line_width;
        }
        float shift = desired_start - min_x;
        if (shift == 0.0f) {
            continue;
        }
        for (auto& fragment : line.fragments) {
            fragment.rect.x += shift;
        }
    }
}

InlineLayoutResult apply_inline_fragments(const std::vector<InlineLine>& lines, const std::vector<InlineRun>& runs,
                                          float base_x, float base_y, bool capture_fragments) {
    InlineLayoutResult result;
    if (lines.empty()) {
        return result;
    }

    result.heights.reserve(lines.size());
    if (capture_fragments) {
        result.fragments.reserve(runs.size());
    }
    size_t last_line = lines.size() - 1;

    for (const auto& line : lines) {
        result.heights.push_back(line.height);
        for (const auto& fragment : line.fragments) {
            InlineFragment resolved = fragment;
            resolved.rect.x += base_x;
            resolved.rect.y += base_y;
            auto& run = runs[resolved.run_index];
            if (run.static_position) {
                run.owner->set_static_position(
                    {run.owner->static_position_is_inline() ? resolved.rect.x : base_x, resolved.rect.y});
                continue;
            }
            if (capture_fragments) {
                result.fragments.push_back(resolved);
            }
            if (run.owner) {
                if (auto inl = run.owner->Inline()) {
                    inl.get().apply_inline_fragment(run.local_index, resolved, run);
                }
            }
            if (resolved.line_index == last_line) {
                float extent = resolved.rect.x + resolved.rect.width - base_x;
                result.last_line_width = std::max(result.last_line_width, extent);
            }
        }
    }

    return result;
}

void update_cursor_for_inline(float& cursor_x, float& cursor_y, float& cursor_line_height, float base_x, float base_y,
                              const InlineLayoutResult& layout) {
    if (layout.heights.empty()) {
        return;
    }

    float total_height = 0.0f;
    for (float h : layout.heights) {
        total_height += h;
    }
    float last_height = layout.heights.back();
    cursor_y = base_y + (total_height - last_height);
    cursor_x = base_x + layout.last_line_width;
    cursor_line_height = std::max(cursor_line_height, last_height);
}

}  // namespace Hummingbird::Layout::InlineLayout
