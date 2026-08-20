#pragma once

#include <stddef.h>

#include <memory>

#include "layout/RenderObject.h"
#include "layout/flow/inline/IInlineParticipant.h"
#include "layout/geometry/Geometry.h"
#include "layout/geometry/metrics/LayoutMetricsUtils.h"

namespace Hummingbird {
namespace DOM {
class Node;
}  // namespace DOM
}  // namespace Hummingbird

namespace Hummingbird::Layout {

class BlockBox : public RenderObject {
public:
    static std::unique_ptr<BlockBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<BlockBox>(new BlockBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

protected:
    explicit BlockBox(const DOM::Node* dom_node) : RenderObject(dom_node) {}

    // How this box's OWN `width`/`min-width`/`max-width` take part in its
    // layout. A table cell overrides this to `Ignore`, because the column
    // algorithm has already consumed those as sizing hints and the column width
    // it produced is now the cell's width — re-applying them here would resolve
    // the same declaration a second time, against a bound the declaration
    // itself created (T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1).
    virtual Metrics::BoxWidthPolicy box_width_policy() const { return Metrics::BoxWidthPolicy::WidthAndMax; }
};

class InlineBlockBox : public BlockBox, public IInlineParticipant {
public:
    static std::unique_ptr<InlineBlockBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<InlineBlockBox>(new InlineBlockBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;
    IInlineParticipant* as_inline_participant() override { return this; }
    const IInlineParticipant* as_inline_participant() const override { return this; }

protected:
    void reset_inline_layout() override;
    void measure_inline(IGraphicsContext& context, const InlineMeasureContext& measure) override;
    void collect_inline_runs(IGraphicsContext& context, std::vector<InlineRun>& runs) override;
    void apply_inline_fragment(size_t index, const InlineFragment& fragment, const InlineRun& run) override;
    void finalize_inline_layout() override;
    void offset_inline_layout(float dx, float dy) override {
        m_rect.x += dx;
        m_rect.y += dy;
    }

private:
    explicit InlineBlockBox(const DOM::Node* dom_node) : BlockBox(dom_node) {}

    bool m_inline_atomic = false;
    float m_inline_measured_width = 0.0f;
    float m_inline_measured_height = 0.0f;
};

}  // namespace Hummingbird::Layout
