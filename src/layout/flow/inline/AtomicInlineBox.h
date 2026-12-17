#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "core/dom/Element.h"
#include "layout/RenderObject.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/flow/inline/InlineLayoutUtils.h"
#include "layout/flow/inline/InlineTypes.h"
#include "layout/flow/inline/InlineVerticalAlignUtils.h"
#include "layout/geometry/metrics/InlineBaselineUtils.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"

namespace Hummingbird::Layout {

// An ATOMIC INLINE: a box that lays out internally like a block-level box of
// some kind, but takes part in its parent's line as a single indivisible unit.
// `inline-block` is one; `inline-flex` is another; `inline-grid` and
// `inline-table` are the same idea again.
//
// The behaviour is identical for all of them and has nothing to do with what
// happens INSIDE the box — measure at a probe, contribute one run, accept one
// fragment. Only the formatting context differs, which is what `Base` supplies.
// So this is a mixin over the block-level box type rather than a class per
// display value:
//
//     class InlineBlockBox : public AtomicInlineBox<BlockBox> { … };
//     class InlineFlexBox  : public AtomicInlineBox<FlexBox>  { … };
//
// Written as a template the first time a SECOND atomic inline was needed, and
// deliberately not by copying the first. Two copies of an atomic-inline
// measurement is the exact shape that produced
// T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1 — the second pass that fixes stale
// descendants was added to one measurement path and not the other, and six
// old.reddit `<li>` rows carried the 100000px probe for a month because of it.
// A template cannot drift from itself.
template <typename Base>
class AtomicInlineBox : public Base, public IInlineParticipant {
public:
    IInlineParticipant* as_inline_participant() override { return this; }
    const IInlineParticipant* as_inline_participant() const override { return this; }

    // An atomic inline shrink-to-fits itself (`apply_atomic_inline_sizing`).
    bool auto_width_fills_available() const override { return false; }

protected:
    explicit AtomicInlineBox(const DOM::Node* dom_node) : Base(dom_node) {}

    void reset_inline_layout() override {
        m_inline_atomic = false;
        m_inline_measured_width = 0.0f;
        m_inline_measured_height = 0.0f;
        m_inline_margins = {};
    }

    // The measurement context carries the CONTAINING BLOCK's content width, and
    // the definite pass inside `measure_atomic_inline` needs it: an atomic
    // inline shrink-to-fits, but a percentage padding on it is a fraction of the
    // block it sits in, not of the width it shrank to. Ignoring the context here
    // made `display: inline-block; padding-left: 50%` come out as no padding at
    // all, because the only pass that could have resolved it was measuring
    // against itself.
    void measure_inline(IGraphicsContext& context, const InlineMeasureContext& measure) override {
        m_inline_atomic = true;
        const auto measured =
            InlineLayout::measure_atomic_inline(context, *this, measure.percent_basis, measure.percent_height_basis);
        m_inline_measured_width = measured.width;
        m_inline_measured_height = measured.height;
        m_inline_margins = InlineLayout::resolve_atomic_inline_margins(this->get_computed_style(), measure);
    }

    void collect_inline_runs(IGraphicsContext& context, std::vector<InlineRun>& runs) override {
        const auto* style = this->get_computed_style();
        Metrics::Insets insets = Metrics::compute_insets(*this);
        const auto* element = dynamic_cast<const DOM::Element*>(this->get_dom_node());
        const bool use_text_baseline = InlineBaselineUtils::needs_text_baseline(element, !this->m_children.empty());
        const float ascent = InlineBaselineUtils::resolve_atomic_inline_ascent(
            context, style, insets, m_inline_measured_height, use_text_baseline);
        runs.push_back(InlineLayout::make_atomic_inline_run(*this, m_inline_measured_width, m_inline_measured_height,
                                                            ascent, m_inline_margins));
    }

    void apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) override {
        if (!m_inline_atomic || index != 0) {
            return;
        }
        this->m_rect = InlineLayout::atomic_inline_border_box(fragment, run);
    }

    // A box that was never measured as an atomic inline was laid out as a block
    // instead, and the rect from that pass would otherwise be painted at a
    // position the line never assigned it.
    void finalize_inline_layout() override {
        if (!m_inline_atomic) {
            this->m_rect = {};
        }
    }

    void offset_inline_layout(float dx, float dy) override {
        this->m_rect.x += dx;
        this->m_rect.y += dy;
    }

    bool m_inline_atomic = false;
    float m_inline_measured_width = 0.0f;
    float m_inline_measured_height = 0.0f;
    InlineLayout::AtomicInlineMargins m_inline_margins{};
};

}  // namespace Hummingbird::Layout
